#ifndef _PARAM_H_
#define _PARAM_H_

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

/* Flags */
static int maccel_mode_set(const char *val, const struct kernel_param *kp) {
  unsigned int mode;
  const int error = kstrtouint(val, 0, &mode);

  if (error)
    return error;
  if (mode > synchronous_gain)
    return -EINVAL;

  mutex_lock(&maccel_param_lock);
  WRITE_ONCE(*(unsigned char *)kp->arg, (unsigned char)mode);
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
