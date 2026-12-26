#ifndef _PARAM_H_
#define _PARAM_H_

#include "accel/hv_lut.h"
#include "accel/lut.h"
#include "accel/mode.h"
#include "fixedptc.h"
#include <linux/kernel.h>
#include <linux/moduleparam.h>
#include <linux/mutex.h>
#include <linux/string.h>
#include <linux/sysfs.h>
#include <linux/types.h>

#define RW_USER_GROUP 0664

/* Defined in accel_k.h; every accepted write republishes the prepared config. */
static void refresh_cached_args(void);

/*
 * Serialise parameter writes with the snapshot refresh that reads all
 * parameters. Without it, two concurrent sysfs writes could each prepare a
 * mixed snapshot and publish them out of order (the seqlock only protects
 * readers against torn publication, not writers against stale prepares).
 */
static DEFINE_MUTEX(maccel_param_lock);

/* Applied preset metadata (shown by `maccel get mode`). */
#define MACCEL_PRESET_NAME_MAX 96
static char PRESET_NAME[MACCEL_PRESET_NAME_MAX];

/*
 * Parameters are fixed point numbers stored in the kernel, not strings.
 *
 * Upstream keeps them as `charp` and re-parses every string with atofp() on
 * every single mouse report. Parsing here, once per sysfs write, takes that
 * work out of the input hot path and lets us reject malformed values instead
 * of feeding them to the acceleration code.
 *
 * The sysfs ABI is unchanged: the CLI writes a raw fixed point integer
 * (e.g. 644245094 == 0.15 * 2^32) and reads one back. A decimal form such as
 * "0.15" is also accepted, because it cannot be confused with a raw value.
 */
static int maccel_fpt_set(const char *val, const struct kernel_param *kp);
static int maccel_fpt_get(char *buffer, const struct kernel_param *kp);

static const struct kernel_param_ops maccel_fpt_ops = {
    .set = maccel_fpt_set,
    .get = maccel_fpt_get,
};

static int parse_fpt(const char *s, fpt *out) {
  bool negative = false;
  bool fractional = false;
  u64 whole = 0;
  u64 fraction = 0;
  u64 scale = 1;
  int digits = 0;
  int fraction_digits = 0;

  while (*s == ' ' || *s == '\t')
    s++;

  if (*s == '-') {
    negative = true;
    s++;
  } else if (*s == '+') {
    s++;
  }

  for (; *s != '\0'; s++) {
    const char c = *s;

    if (c == '\n' || c == ' ' || c == '\t')
      break;

    if (c == '.') {
      if (fractional)
        return -EINVAL;
      fractional = true;
      continue;
    }

    if (c < '0' || c > '9')
      return -EINVAL;

    digits++;

    if (!fractional) {
      if (whole > (U64_MAX - 9) / 10)
        return -ERANGE;
      whole = whole * 10 + (u64)(c - '0');
    } else if (fraction_digits < 9) {
      fraction = fraction * 10 + (u64)(c - '0');
      scale *= 10;
      fraction_digits++;
    }
  }

  if (digits == 0 || (fractional && fraction_digits == 0))
    return -EINVAL;

  fpt parsed;

  if (fractional) {
    /* A human readable decimal, e.g. "0.15". */
    if (whole > (u64)INT_MAX)
      return -ERANGE;
    parsed = fpt_fromint((fpt)whole);
    if (scale > 1)
      parsed = fpt_add(parsed, fpt_div(fpt_fromint((fpt)fraction),
                                       fpt_fromint((fpt)scale)));
  } else {
    /* Already fixed point, as written by maccel-cli. */
    parsed = (fpt)whole;
  }

  *out = negative ? -parsed : parsed;
  return 0;
}

static int maccel_fpt_set(const char *val, const struct kernel_param *kp) {
  fpt parsed;

  const int error = parse_fpt(val, &parsed);
  if (error)
    return error;

  mutex_lock(&maccel_param_lock);
  WRITE_ONCE(*(fpt *)kp->arg, parsed);
  refresh_cached_args();
  mutex_unlock(&maccel_param_lock);
  return 0;
}

static int maccel_fpt_get(char *buffer, const struct kernel_param *kp) {
  return sysfs_emit(buffer, "%lld\n", (long long)READ_ONCE(*(fpt *)kp->arg));
}

#define FPT_PARAM(param, default_value, desc)                                  \
  static fpt maccel_##param = (default_value);                                 \
  module_param_cb(param, &maccel_fpt_ops, &maccel_##param, RW_USER_GROUP);     \
  MODULE_PARM_DESC(param, desc);

FPT_PARAM(SENS_MULT, 4294967296LL,
          "A factor applied by the sensitivity calculation after ACCEL is "
          "applied.");
FPT_PARAM(YX_RATIO, 4294967296LL,
          "A factor (Y/X) by which the final sensitivity calculated is "
          "multiplied to produce the sensitivity applied to the Y axis.");
FPT_PARAM(INPUT_DPI, 4294967296000LL,
          "The DPI of the mouse, used to normalize input to 1000 DPI "
          "equivalent for consistent acceleration across different mice.");
FPT_PARAM(ANGLE_ROTATION, 0,
          "Apply rotation (degrees) to the mouse movement input");

/* For Linear Mode */

FPT_PARAM(ACCEL, 0, "Control the sensitivity calculation.");
FPT_PARAM(
    OFFSET, 0,
    "Input speed threshold (counts/ms) before acceleration begins.");
FPT_PARAM(OUTPUT_CAP, 0, "Control the maximum sensitivity.");

/* For Natural Mode */

FPT_PARAM(DECAY_RATE, 429496730LL, "Decay rate of the Natural curve.");
FPT_PARAM(LIMIT, 6442450944LL, "Limit of the Natural curve.");

/* For Synchronous Mode */

FPT_PARAM(GAMMA, 4294967296LL,
          "Control how fast you get from low to fast around the midpoint");
FPT_PARAM(SMOOTH, 2147483648LL,
          "Control the suddeness of the sensitivity increase.");
FPT_PARAM(MOTIVITY, 6442450944LL,
          "Set the maximum sensitivity while also setting the minimum to "
          "1/MOTIVITY");
FPT_PARAM(SYNC_SPEED, 21474836480LL,
          "Set The middle sensitivity between you min and max sensitivity");

/* For Synchronous Gain Mode (mode 4) */

FPT_PARAM(SYNC_GAIN_GAMMA, 4294967296LL,
          "Control how fast Synchronous Gain changes around the midpoint.");
FPT_PARAM(SYNC_GAIN_SMOOTH, 2147483648LL,
          "Control the suddenness of the Synchronous Gain increase.");
FPT_PARAM(SYNC_GAIN_MOTIVITY, 6442450944LL,
          "Set the Synchronous Gain maximum and reciprocal minimum.");
FPT_PARAM(SYNC_GAIN_SPEED, 21474836480LL,
          "Set the midpoint speed for Synchronous Gain.");

/* For Look-up Table Mode (mode 5) */

/*
 * Parse a comma-separated fixed-point list (raw values or decimals, same
 * syntax as single parameters) into table slots. Reject garbage and more
 * than LUT_MAX_POINTS entries; an empty/whitespace string clears the table.
 */
static int parse_fpt_list_limit(const char *s, fpt *out, unsigned int max,
                                unsigned int *count_out) {
  unsigned int count = 0;

  for (;;) {
    const char *start;
    size_t len;
    char token[32];
    int error;

    while (*s == ' ' || *s == '\t')
      s++;
    if (*s == '\0' || *s == '\n')
      break;
    if (*s == ',')
      return -EINVAL;

    start = s;
    while (*s != '\0' && *s != ',' && *s != '\n' && *s != ' ' && *s != '\t')
      s++;
    len = (size_t)(s - start);
    if (len == 0 || len >= sizeof(token))
      return -EINVAL;
    if (count >= max)
      return -EINVAL;

    memcpy(token, start, len);
    token[len] = '\0';
    error = parse_fpt(token, &out[count]);
    if (error)
      return error;
    count++;

    while (*s == ' ' || *s == '\t')
      s++;
    if (*s == '\0' || *s == '\n')
      break;
    if (*s != ',')
      return -EINVAL;
    s++;
  }

  *count_out = count;
  return 0;
}

static fpt PARSE_TABLE_SCRATCH[DIMENSION_TABLE_MAX_POINTS];

static int set_fpt_table_limit(const char *val, fpt *table,
                               unsigned int *count, unsigned int max) {
  unsigned int n;
  unsigned int i;
  int error;

  mutex_lock(&maccel_param_lock);
  error = parse_fpt_list_limit(val, PARSE_TABLE_SCRATCH, max, &n);
  if (error) {
    mutex_unlock(&maccel_param_lock);
    return error;
  }
  for (i = 0; i < n; i++)
    table[i] = PARSE_TABLE_SCRATCH[i];
  WRITE_ONCE(*count, n);
  if (table == LUT_TABLE_X || table == LUT_TABLE_Y ||
      table == LUT_VX_TABLE || table == LUT_VY_TABLE ||
      table == BIAS_TABLE || table == DIMENSION_TABLE)
    PRESET_NAME[0] = '\0';
  refresh_cached_args();
  mutex_unlock(&maccel_param_lock);
  return 0;
}

static int get_fpt_table_limit(char *buffer, const fpt *table,
                               unsigned int count, unsigned int max) {
  int written = 0;
  unsigned int i;

  if (count > max)
    count = max;
  for (i = 0; i < count; i++)
    written += sysfs_emit_at(buffer, written, i ? ",%lld" : "%lld",
                             (long long)READ_ONCE(table[i]));
  written += sysfs_emit_at(buffer, written, "\n");
  return written;
}

static int set_lut_table(const char *val, fpt *table, unsigned int *count) {
  return set_fpt_table_limit(val, table, count, LUT_MAX_POINTS);
}

static int get_lut_table(char *buffer, const fpt *table, unsigned int count) {
  return get_fpt_table_limit(buffer, table, count, LUT_MAX_POINTS);
}

static int maccel_lut_x_set(const char *val, const struct kernel_param *kp) {
  (void)kp;
  return set_lut_table(val, LUT_TABLE_X, &LUT_COUNT_X);
}

static int maccel_lut_x_get(char *buffer, const struct kernel_param *kp) {
  (void)kp;
  return get_lut_table(buffer, LUT_TABLE_X, READ_ONCE(LUT_COUNT_X));
}

static int maccel_lut_y_set(const char *val, const struct kernel_param *kp) {
  (void)kp;
  return set_lut_table(val, LUT_TABLE_Y, &LUT_COUNT_Y);
}

static int maccel_lut_y_get(char *buffer, const struct kernel_param *kp) {
  (void)kp;
  return get_lut_table(buffer, LUT_TABLE_Y, READ_ONCE(LUT_COUNT_Y));
}

static const struct kernel_param_ops maccel_lut_x_ops = {
    .set = maccel_lut_x_set,
    .get = maccel_lut_x_get,
};
static const struct kernel_param_ops maccel_lut_y_ops = {
    .set = maccel_lut_y_set,
    .get = maccel_lut_y_get,
};

module_param_cb(LUT_X, &maccel_lut_x_ops, NULL, RW_USER_GROUP);
MODULE_PARM_DESC(LUT_X,
                 "Look-up table input speeds (counts/ms at 1000 DPI), comma "
                 "separated fixed-point values or decimals (up to 128).");
module_param_cb(LUT_Y, &maccel_lut_y_ops, NULL, RW_USER_GROUP);
MODULE_PARM_DESC(LUT_Y,
                 "Look-up table sensitivity multipliers, one per LUT_X entry, "
                 "comma separated fixed-point values or decimals.");

/* For H/V Look-up Table Mode (mode 6) */

static int maccel_lut_vx_set(const char *val, const struct kernel_param *kp) {
  (void)kp;
  return set_lut_table(val, LUT_VX_TABLE, &LUT_VX_COUNT);
}

static int maccel_lut_vx_get(char *buffer, const struct kernel_param *kp) {
  (void)kp;
  return get_lut_table(buffer, LUT_VX_TABLE, READ_ONCE(LUT_VX_COUNT));
}

static int maccel_lut_vy_set(const char *val, const struct kernel_param *kp) {
  (void)kp;
  return set_lut_table(val, LUT_VY_TABLE, &LUT_VY_COUNT);
}

static int maccel_lut_vy_get(char *buffer, const struct kernel_param *kp) {
  (void)kp;
  return get_lut_table(buffer, LUT_VY_TABLE, READ_ONCE(LUT_VY_COUNT));
}

static const struct kernel_param_ops maccel_lut_vx_ops = {
    .set = maccel_lut_vx_set,
    .get = maccel_lut_vx_get,
};
static const struct kernel_param_ops maccel_lut_vy_ops = {
    .set = maccel_lut_vy_set,
    .get = maccel_lut_vy_get,
};

module_param_cb(LUT_VX, &maccel_lut_vx_ops, NULL, RW_USER_GROUP);
MODULE_PARM_DESC(LUT_VX,
                 "Vertical look-up table input speeds for mode 6 (counts/ms "
                 "at 1000 DPI), comma separated fixed-point values or "
                 "decimals (up to 128).");
module_param_cb(LUT_VY, &maccel_lut_vy_ops, NULL, RW_USER_GROUP);
MODULE_PARM_DESC(LUT_VY,
                 "Vertical look-up table sensitivity multipliers for mode 6, "
                 "one per LUT_VX entry, comma separated fixed-point values or "
                 "decimals.");

static int maccel_speed_metric_set(const char *val,
                                   const struct kernel_param *kp) {
  unsigned int metric;
  const int error = kstrtouint(val, 0, &metric);

  if (error)
    return error;
  if (metric > SPEED_METRIC_MAX)
    return -EINVAL;

  mutex_lock(&maccel_param_lock);
  WRITE_ONCE(*(unsigned char *)kp->arg, (unsigned char)metric);
  refresh_cached_args();
  mutex_unlock(&maccel_param_lock);
  return 0;
}

static int maccel_speed_metric_get(char *buffer,
                                   const struct kernel_param *kp) {
  return sysfs_emit(buffer, "%u\n",
                    (unsigned int)READ_ONCE(*(unsigned char *)kp->arg));
}

static const struct kernel_param_ops maccel_speed_metric_ops = {
    .set = maccel_speed_metric_set,
    .get = maccel_speed_metric_get,
};

static unsigned char PARAM_SPEED_METRIC = SPEED_METRIC_EUCLIDEAN;
module_param_cb(SPEED_METRIC, &maccel_speed_metric_ops, &PARAM_SPEED_METRIC,
                RW_USER_GROUP);
MODULE_PARM_DESC(SPEED_METRIC,
                 "Mode 6 input speed metric: 0 = Independent, 1 = Euclidean, "
                 "2 = Max component.");

/* Full Custom Curve profile stages used by Developer's Curve 2-4. */
FPT_PARAM(BIAS_MODE, 0,
          "Mode 6 bidirectional sensitivity bias strength (0 = off, 1 = full).");
FPT_PARAM(IN_SMOOTH, 0,
          "Mode 6 input velocity smoothing coefficient "
          "(-ln(2)/time_ms; 0 = off).");
FPT_PARAM(OUT_SMOOTH, 0,
          "Mode 6 output smoothing coefficient "
          "(-ln(2)/time_ms; 0 = off).");
FPT_PARAM(SMOOTH_HAND, -407814311LL,
          "Mode 6 hand-acceleration detector smoothing coefficient.");
FPT_PARAM(HAND_AXL_SCALE, 0,
          "Mode 6 hand-acceleration modulation scale (0 = off).");
FPT_PARAM(HAND_AXL_CAP, 8589934592LL,
          "Mode 6 hand-acceleration modulation limit (default 2.0).");

static int maccel_bias_table_set(const char *val, const struct kernel_param *kp) {
  (void)kp;
  return set_fpt_table_limit(val, BIAS_TABLE, &BIAS_COUNT,
                             BIAS_TABLE_MAX_POINTS);
}

static int maccel_bias_table_get(char *buffer, const struct kernel_param *kp) {
  (void)kp;
  return get_fpt_table_limit(buffer, BIAS_TABLE, READ_ONCE(BIAS_COUNT),
                             BIAS_TABLE_MAX_POINTS);
}

static int maccel_dimension_table_set(const char *val,
                                      const struct kernel_param *kp) {
  (void)kp;
  return set_fpt_table_limit(val, DIMENSION_TABLE, &DIMENSION_COUNT,
                             DIMENSION_TABLE_MAX_POINTS);
}

static int maccel_dimension_table_get(char *buffer,
                                      const struct kernel_param *kp) {
  (void)kp;
  return get_fpt_table_limit(buffer, DIMENSION_TABLE,
                             READ_ONCE(DIMENSION_COUNT),
                             DIMENSION_TABLE_MAX_POINTS);
}

static const struct kernel_param_ops maccel_bias_table_ops = {
    .set = maccel_bias_table_set,
    .get = maccel_bias_table_get,
};
static const struct kernel_param_ops maccel_dimension_table_ops = {
    .set = maccel_dimension_table_set,
    .get = maccel_dimension_table_get,
};

module_param_cb(BIAS_TABLE, &maccel_bias_table_ops, NULL, RW_USER_GROUP);
MODULE_PARM_DESC(BIAS_TABLE,
                 "Mode 6 bias table, 128 samples from 0 to 1 across 0-90 "
                 "degrees; fixed-point values or decimals.");
module_param_cb(DIMENSION_TABLE, &maccel_dimension_table_ops, NULL,
                RW_USER_GROUP);
MODULE_PARM_DESC(DIMENSION_TABLE,
                 "Mode 6 dimension table, 360 samples (degrees 0-359); "
                 "fixed-point values or decimals.");

static int maccel_hand_axl_mode_set(const char *val,
                                    const struct kernel_param *kp) {
  unsigned int v;
  const int error = kstrtouint(val, 0, &v);
  if (error)
    return error;
  if (v > HAND_AXL_MODE_ACCELERATION)
    return -EINVAL;
  mutex_lock(&maccel_param_lock);
  WRITE_ONCE(*(unsigned char *)kp->arg, (unsigned char)v);
  refresh_cached_args();
  mutex_unlock(&maccel_param_lock);
  return 0;
}

static int maccel_hand_axl_mode_get(char *buffer,
                                    const struct kernel_param *kp) {
  return sysfs_emit(buffer, "%u\n",
                    (unsigned int)READ_ONCE(*(unsigned char *)kp->arg));
}

static const struct kernel_param_ops maccel_hand_axl_mode_ops = {
    .set = maccel_hand_axl_mode_set,
    .get = maccel_hand_axl_mode_get,
};
static unsigned char PARAM_HAND_AXL_MODE = HAND_AXL_MODE_DECELERATION;
module_param_cb(HAND_AXL_MODE, &maccel_hand_axl_mode_ops, &PARAM_HAND_AXL_MODE,
                RW_USER_GROUP);
MODULE_PARM_DESC(HAND_AXL_MODE,
                 "Mode 6 hand-accel modulation trigger: 0 = deceleration, "
                 "1 = acceleration.");

static int maccel_hand_axl_target_set(const char *val,
                                      const struct kernel_param *kp) {
  unsigned int v;
  const int error = kstrtouint(val, 0, &v);
  if (error)
    return error;
  if (v > HAND_AXL_TARGET_SENSITIVITY)
    return -EINVAL;
  mutex_lock(&maccel_param_lock);
  WRITE_ONCE(*(unsigned char *)kp->arg, (unsigned char)v);
  refresh_cached_args();
  mutex_unlock(&maccel_param_lock);
  return 0;
}

static int maccel_hand_axl_target_get(char *buffer,
                                      const struct kernel_param *kp) {
  return sysfs_emit(buffer, "%u\n",
                    (unsigned int)READ_ONCE(*(unsigned char *)kp->arg));
}

static const struct kernel_param_ops maccel_hand_axl_target_ops = {
    .set = maccel_hand_axl_target_set,
    .get = maccel_hand_axl_target_get,
};
static unsigned char PARAM_HAND_AXL_TARGET = HAND_AXL_TARGET_NONE;
module_param_cb(HAND_AXL_TARGET, &maccel_hand_axl_target_ops,
                &PARAM_HAND_AXL_TARGET, RW_USER_GROUP);
MODULE_PARM_DESC(HAND_AXL_TARGET,
                 "Mode 6 hand-accel target: 0 = off, 1 = velocity, "
                 "2 = sensitivity.");

static int maccel_dimension_target_set(const char *val,
                                       const struct kernel_param *kp) {
  unsigned int v;
  const int error = kstrtouint(val, 0, &v);
  if (error)
    return error;
  if (v > DIMENSION_TARGET_SENSITIVITY)
    return -EINVAL;
  mutex_lock(&maccel_param_lock);
  WRITE_ONCE(*(unsigned char *)kp->arg, (unsigned char)v);
  refresh_cached_args();
  mutex_unlock(&maccel_param_lock);
  return 0;
}

static int maccel_dimension_target_get(char *buffer,
                                       const struct kernel_param *kp) {
  return sysfs_emit(buffer, "%u\n",
                    (unsigned int)READ_ONCE(*(unsigned char *)kp->arg));
}

static const struct kernel_param_ops maccel_dimension_target_ops = {
    .set = maccel_dimension_target_set,
    .get = maccel_dimension_target_get,
};
static unsigned char PARAM_DIMENSION_TARGET = DIMENSION_TARGET_NONE;
module_param_cb(DIMENSION_TARGET, &maccel_dimension_target_ops,
                &PARAM_DIMENSION_TARGET, RW_USER_GROUP);
MODULE_PARM_DESC(DIMENSION_TARGET,
                 "Mode 6 Dimension target: 0 = off, 1 = velocity, "
                 "2 = sensitivity.");

static int maccel_preset_set(const char *val, const struct kernel_param *kp) {
  size_t len;
  (void)kp;

  while (*val == ' ' || *val == '\t')
    val++;
  len = strlen(val);
  while (len > 0 &&
         (val[len - 1] == '\n' || val[len - 1] == '\r' ||
          val[len - 1] == ' ' || val[len - 1] == '\t'))
    len--;
  if (len >= MACCEL_PRESET_NAME_MAX)
    len = MACCEL_PRESET_NAME_MAX - 1;

  mutex_lock(&maccel_param_lock);
  memcpy(PRESET_NAME, val, len);
  PRESET_NAME[len] = '\0';
  mutex_unlock(&maccel_param_lock);
  return 0;
}

static int maccel_preset_get(char *buffer, const struct kernel_param *kp) {
  (void)kp;
  return sysfs_emit(buffer, "%s\n", PRESET_NAME);
}

static const struct kernel_param_ops maccel_preset_ops = {
    .set = maccel_preset_set,
    .get = maccel_preset_get,
};

module_param_cb(PRESET, &maccel_preset_ops, NULL, RW_USER_GROUP);
MODULE_PARM_DESC(PRESET,
                 "Applied Custom Curve preset name/slug (displayed by the CLI).");

/* Flags */
static int maccel_mode_set(const char *val, const struct kernel_param *kp) {
  unsigned int mode;
  const int error = kstrtouint(val, 0, &mode);

  if (error)
    return error;
  if (mode > hv_lut)
    return -EINVAL;

  mutex_lock(&maccel_param_lock);
  WRITE_ONCE(*(unsigned char *)kp->arg, (unsigned char)mode);
  PRESET_NAME[0] = '\0';
  refresh_cached_args();
  mutex_unlock(&maccel_param_lock);
  return 0;
}

static int maccel_mode_get(char *buffer, const struct kernel_param *kp) {
  return sysfs_emit(buffer, "%u\n",
                    (unsigned int)READ_ONCE(*(unsigned char *)kp->arg));
}

static const struct kernel_param_ops maccel_mode_ops = {
    .set = maccel_mode_set,
    .get = maccel_mode_get,
};

#define PARAM_FLAG(param, default_value, desc)                                 \
  unsigned char PARAM_##param = default_value;                                 \
  module_param_cb(param, &maccel_mode_ops, &PARAM_##param, RW_USER_GROUP);     \
  MODULE_PARM_DESC(param, desc);

PARAM_FLAG(MODE, linear, "Desired type of acceleration.");

#endif // !_PARAM_H_
