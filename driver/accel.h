#ifndef _ACCEL_H_
#define _ACCEL_H_

#include "accel/linear.h"
#include "accel/lut.h"
#include "accel/hv_lut.h"
#include "accel/mode.h"
#include "accel/natural.h"
#include "accel/synchronous.h"
#include "accel/synchronous_gain.h"
#include "dbg.h"
#include "fixedptc.h"
#include "math.h"
#include "speed.h"

struct no_accel_curve_args {};

union __accel_args {
  struct natural_curve_args natural;
  struct linear_curve_args linear;
  struct synchronous_curve_args synchronous;
  struct synchronous_gain_curve_args synchronous_gain;
  struct lut_curve_args lut;
  struct hv_lut_curve_args hv_lut;
  struct no_accel_curve_args no_accel;
};

struct accel_args {
  fpt sens_mult;
  fpt yx_ratio;
  fpt input_dpi;
  fpt angle_rotation_deg;

  enum accel_mode tag;
  union __accel_args args;
};

/*
 * Everything derived from the parameters that does not change between
 * reports: the DPI factor, the rotation sine/cosine and the curve constants.
 * Built when a parameter is written, not per report (upstream PR #127).
 */
union __prepared_accel_args {
  struct prepared_natural_curve_args natural;
  struct prepared_linear_curve_args linear;
  struct prepared_synchronous_curve_args synchronous;
  struct prepared_synchronous_gain_curve_args synchronous_gain;
  struct prepared_lut_curve_args lut;
  struct prepared_hv_lut_curve_args hv_lut;
  struct no_accel_curve_args no_accel;
};

struct prepared_accel_args {
  fpt sens_mult;
  fpt yx_ratio;
  fpt dpi_factor;
  fpt cos_angle;
  fpt sin_angle;
  bool rotation_enabled;
  enum accel_mode tag;
  union __prepared_accel_args args;
};

const fpt NORMALIZED_DPI = fpt_fromint(1000);

/*
 * Fractional movement left over from the previous report. Windows keeps one
 * of these per axis, per mouse; keeping it in the caller's struct (instead of
 * a file static) is what makes two mice independent of each other.
 */
struct accel_carry {
  fpt x;
  fpt y;
};

/*
 * Bounds for anything a parameter file can hold.
 *
 * Without them an out of range value (a negative sensitivity, a zero DPI, a
 * cap below 1) either freezes the pointer or inverts an axis, because the
 * curve maths happily produces negative and zero gains. Values are clamped
 * rather than rejected so a half written parameter set still moves the mouse.
 */
#define MACCEL_MAX_SENS_MULT fpt_rconst(16.0)
#define MACCEL_MAX_YX_RATIO fpt_rconst(16.0)
#define MACCEL_MAX_ACCEL fpt_rconst(128.0)
#define MACCEL_MAX_OFFSET fpt_rconst(1000.0)
#define MACCEL_MAX_OUTPUT_CAP fpt_rconst(64.0)
#define MACCEL_MAX_TOTAL_SENS fpt_rconst(64.0)
#define MACCEL_MIN_SENS_MULT fpt_rconst(0.01)
/* Midpoint speed beyond this is far past any real device's report rate. */
#define MACCEL_MAX_SYNC_SPEED fpt_rconst(16384.0)
/* Physically impossible for one report; guards fixed point overflow. */
#define MACCEL_MAX_INPUT 4096
/* 100000 is not representable in Q16.16 (32-bit fixed point). */
#if FIXEDPT_BITS == 64
#define MACCEL_MAX_INPUT_DPI fpt_rconst(100000.0)
#else
#define MACCEL_MAX_INPUT_DPI fpt_rconst(16000.0)
#endif

static inline fpt fpt_clamp(fpt value, fpt low, fpt high) {
  if (value < low)
    return low;
  if (value > high)
    return high;
  return value;
}

/* Bounds shared by legacy Synchronous and Synchronous Gain (same S-curve). */
static inline void sanitize_sync_curve(fpt *gamma, fpt *smooth, fpt *motivity,
                                       fpt *sync_speed) {
  if (*gamma <= 0)
    *gamma = FIXEDPT_ONE;
  *gamma = fpt_clamp(*gamma, fpt_rconst(0.001), fpt_rconst(8.0));
  *smooth = fpt_clamp(*smooth, 0, FIXEDPT_ONE);
  /* ln(1) == 0 would divide by zero inside the curve. */
  if (*motivity <= fpt_rconst(1.01))
    *motivity = fpt_rconst(1.01);
  *motivity = fpt_clamp(*motivity, fpt_rconst(1.01), fpt_rconst(16.0));
  if (*sync_speed <= fpt_rconst(0.01))
    *sync_speed = fpt_rconst(0.01);
  *sync_speed = fpt_clamp(*sync_speed, fpt_rconst(0.01), MACCEL_MAX_SYNC_SPEED);
}

static inline void sanitize_accel_args(struct accel_args *args) {
  if (args->input_dpi <= 0)
    args->input_dpi = NORMALIZED_DPI;
  /* A DPI below 1 makes 1000/dpi large enough to overflow fixed point. */
  if (args->input_dpi < FIXEDPT_ONE)
    args->input_dpi = FIXEDPT_ONE;
  if (args->input_dpi > MACCEL_MAX_INPUT_DPI)
    args->input_dpi = MACCEL_MAX_INPUT_DPI;
  if (args->angle_rotation_deg != 0) {
    /* Keep the sine/cosine arguments finite and small. */
    args->angle_rotation_deg =
        fpt_clamp(args->angle_rotation_deg, fpt_rconst(-360.0),
                  fpt_rconst(360.0));
  }
  args->sens_mult = fpt_clamp(args->sens_mult, MACCEL_MIN_SENS_MULT,
                              MACCEL_MAX_SENS_MULT);
  args->yx_ratio =
      fpt_clamp(args->yx_ratio, MACCEL_MIN_SENS_MULT, MACCEL_MAX_YX_RATIO);

  switch (args->tag) {
  case linear: {
    struct linear_curve_args *linear = &args->args.linear;
    linear->accel = fpt_clamp(linear->accel, 0, MACCEL_MAX_ACCEL);
    linear->offset = fpt_clamp(linear->offset, 0, MACCEL_MAX_OFFSET);
    if (linear->output_cap > 0)
      linear->output_cap = fpt_clamp(linear->output_cap, FIXEDPT_ONE,
                                     MACCEL_MAX_OUTPUT_CAP);
    break;
  }
  case natural: {
    /*
     * decay_rate <= 0 and limit <= 1 already mean "no acceleration" in
     * __natural_sens_fun(), and its only division is by fpt_abs(limit),
     * which is guarded there. Denormal values just below the limits make the
     * reciprocal blow up, so keep them off the edge.
     */
    struct natural_curve_args *natural = &args->args.natural;
    if (natural->decay_rate > 0 &&
        natural->decay_rate < fpt_rconst(0.001))
      natural->decay_rate = fpt_rconst(0.001);
    if (natural->limit > FIXEDPT_ONE &&
        natural->limit < fpt_rconst(1.001))
      natural->limit = fpt_rconst(1.001);
    natural->offset = fpt_clamp(natural->offset, 0, MACCEL_MAX_OFFSET);
    break;
  }
  case synchronous: {
    struct synchronous_curve_args *sync = &args->args.synchronous;
    sanitize_sync_curve(&sync->gamma, &sync->smooth, &sync->motivity,
                        &sync->sync_speed);
    break;
  }
  case synchronous_gain: {
    struct synchronous_gain_curve_args *gain = &args->args.synchronous_gain;
    sanitize_sync_curve(&gain->gamma, &gain->smooth, &gain->motivity,
                        &gain->sync_speed);
    break;
  }
  case hv_lut: {
    if (args->args.hv_lut.metric > SPEED_METRIC_MAX)
      args->args.hv_lut.metric = SPEED_METRIC_EUCLIDEAN;
    break;
  }
  case lut:
  case no_accel:
  default:
    break;
  }
}

const fpt DEG_TO_RAD_FACTOR = fpt_xdiv(FIXEDPT_PI, fpt_rconst(180));

/*
 * Fill a caller-owned prepared config. The kernel refresh path keeps this
 * destination in a static slot (the LUT preparation makes the union ~3 KB);
 * a report only ever dereferences it under the seqlock, never copies it.
 */
static inline void prepare_accel_args_into(const struct accel_args *input,
                                           struct prepared_accel_args *prepared) {
  struct accel_args args = *input;

  sanitize_accel_args(&args);

  prepared->sens_mult = args.sens_mult;
  prepared->yx_ratio = args.yx_ratio;
  prepared->dpi_factor = fpt_div(NORMALIZED_DPI, args.input_dpi);
  prepared->cos_angle = FIXEDPT_ONE;
  prepared->sin_angle = 0;
  prepared->rotation_enabled = args.angle_rotation_deg != 0;
  prepared->tag = args.tag;

  if (prepared->rotation_enabled) {
    fpt radians = fpt_mul(args.angle_rotation_deg, DEG_TO_RAD_FACTOR);
    prepared->cos_angle = fpt_cos(radians);
    prepared->sin_angle = fpt_sin(radians);
  }

  switch (args.tag) {
  case synchronous_gain:
    prepared->args.synchronous_gain =
        prepare_synchronous_gain_curve_args(args.args.synchronous_gain);
    break;
  case synchronous:
    prepared->args.synchronous =
        prepare_synchronous_curve_args(args.args.synchronous);
    break;
  case natural:
    prepared->args.natural = prepare_natural_curve_args(args.args.natural);
    break;
  case linear:
    prepared->args.linear = prepare_linear_curve_args(args.args.linear);
    break;
  case lut:
    prepare_lut_curve_args_into(&prepared->args.lut);
    break;
  case hv_lut:
    prepare_hv_lut_curve_args_into(&prepared->args.hv_lut,
                                   args.args.hv_lut.metric);
    break;
  case no_accel:
  default:
    break;
  }
}

/* Convenience wrapper for userspace tests / single-shot callers. */
static inline struct prepared_accel_args
prepare_accel_args(struct accel_args args) {
  struct prepared_accel_args prepared;

  prepare_accel_args_into(&args, &prepared);
  return prepared;
}

/**
 * Calculate the factor by which to multiply the input vector
 * in order to get the desired output speed.
 *
 */
static inline struct vector sensitivity(fpt input_speed,
                                        struct accel_args args) {
  fpt sens;

  switch (args.tag) {
  case hv_lut: {
    struct prepared_hv_lut_curve_args hv =
        prepare_hv_lut_curve_args(args.args.hv_lut.metric);
    return prepared_hv_lut_sensitivity(input_speed, input_speed, &hv,
                                       args.sens_mult, args.yx_ratio);
  }
  case lut:
    dbg("accel mode %d: lut", args.tag);
    sens = __lut_sens_fun(input_speed, args.args.lut);
    break;
  case synchronous_gain:
    dbg("accel mode %d: synchronous_gain", args.tag);
    sens = __synchronous_gain_sens_fun(input_speed,
                                       args.args.synchronous_gain);
    break;
  case synchronous:
    dbg("accel mode %d: synchronous", args.tag);
    sens = __synchronous_sens_fun(input_speed, args.args.synchronous);
    break;
  case natural:
    dbg("accel mode %d: natural", args.tag);
    sens = __natural_sens_fun(input_speed, args.args.natural);
    break;
  case linear:
    dbg("accel mode %d: linear", args.tag);
    sens = __linear_sens_fun(input_speed, args.args.linear);
    break;
  case no_accel:
    dbg("accel mode %d: no_accel", args.tag);
    sens = FIXEDPT_ONE;
    break;
  default:
    sens = FIXEDPT_ONE;
  }
  sens = fpt_mul(sens, args.sens_mult);
  return (struct vector){sens, fpt_mul(sens, args.yx_ratio)};
}

static inline struct vector
prepared_sensitivity(fpt input_speed,
                     const struct prepared_accel_args *args) {
  fpt sens;

  switch (args->tag) {
  case hv_lut:
    return prepared_hv_lut_sensitivity(input_speed, input_speed,
                                       &args->args.hv_lut, args->sens_mult,
                                       args->yx_ratio);
  case lut:
    dbg("accel mode %d: lut", args->tag);
    sens = __prepared_lut_sens_fun(input_speed, &args->args.lut);
    break;
  case synchronous_gain:
    dbg("accel mode %d: synchronous_gain", args->tag);
    sens = __prepared_synchronous_gain_sens_fun(
        input_speed, &args->args.synchronous_gain);
    break;
  case synchronous:
    dbg("accel mode %d: synchronous", args->tag);
    sens = __prepared_synchronous_sens_fun(input_speed,
                                           &args->args.synchronous);
    break;
  case natural:
    dbg("accel mode %d: natural", args->tag);
    sens = __prepared_natural_sens_fun(input_speed, &args->args.natural);
    break;
  case linear:
    dbg("accel mode %d: linear", args->tag);
    sens = __prepared_linear_sens_fun(input_speed, &args->args.linear);
    break;
  case no_accel:
    dbg("accel mode %d: no_accel", args->tag);
    sens = FIXEDPT_ONE;
    break;
  default:
    sens = FIXEDPT_ONE;
  }
  sens = fpt_mul(sens, args->sens_mult);
  return (struct vector){sens, fpt_mul(sens, args->yx_ratio)};
}

static inline void
f_accelerate_prepared(int *x, int *y, fpt time_interval_ms,
                      const struct prepared_accel_args *args,
                      struct accel_carry *carry) {
  /*
   * No usable interval (two reports in the same clock tick, or a caller that
   * passed zero): leave the movement untouched instead of dividing by zero.
   */
  if (time_interval_ms <= 0)
    return;

  if (*x > MACCEL_MAX_INPUT)
    *x = MACCEL_MAX_INPUT;
  else if (*x < -MACCEL_MAX_INPUT)
    *x = -MACCEL_MAX_INPUT;
  if (*y > MACCEL_MAX_INPUT)
    *y = MACCEL_MAX_INPUT;
  else if (*y < -MACCEL_MAX_INPUT)
    *y = -MACCEL_MAX_INPUT;

  fpt dx = fpt_fromint(*x);
  fpt dy = fpt_fromint(*y);

  if (args->rotation_enabled) {
    fpt dx_rot = fpt_mul(dx, args->cos_angle) - fpt_mul(dy, args->sin_angle);
    fpt dy_rot = fpt_mul(dx, args->sin_angle) + fpt_mul(dy, args->cos_angle);

    dbg("rotated x:               %s", fptoa(dx_rot));
    dbg("rotated y:               %s", fptoa(dy_rot));

    dx = dx_rot;
    dy = dy_rot;
  }

  dbg("in                        (%d, %d)", *x, *y);
  dbg("in: x (fpt conversion) %s", fptoa(dx));
  dbg("in: y (fpt conversion) %s", fptoa(dy));

  dbg("dpi adjustment factor:     %s", fptoa(args->dpi_factor));
  dx = fpt_mul(dx, args->dpi_factor);
  dy = fpt_mul(dy, args->dpi_factor);

  struct vector sens;
  if (args->tag == hv_lut) {
    const struct prepared_hv_lut_curve_args *hv = &args->args.hv_lut;
    fpt speed_x;
    fpt speed_y;

    if (hv->metric == SPEED_METRIC_INDEPENDENT) {
      speed_x = hv_clamp_speed(fpt_div(fpt_abs(dx), time_interval_ms));
      speed_y = hv_clamp_speed(fpt_div(fpt_abs(dy), time_interval_ms));
      maccel_set_last_speed(speed_x > speed_y ? speed_x : speed_y);
    } else if (hv->metric == SPEED_METRIC_MAX) {
      fpt ax = fpt_abs(dx);
      fpt ay = fpt_abs(dy);
      fpt speed = hv_clamp_speed(
          fpt_div(ax > ay ? ax : ay, time_interval_ms));
      speed_x = speed;
      speed_y = speed;
      maccel_set_last_speed(speed);
    } else {
      fpt speed = hv_clamp_speed(input_speed(dx, dy, time_interval_ms));
      speed_x = speed;
      speed_y = speed;
    }
    sens = prepared_hv_lut_sensitivity(speed_x, speed_y, hv,
                                       args->sens_mult, args->yx_ratio);
  } else {
    fpt speed_in = input_speed(dx, dy, time_interval_ms);
    sens = prepared_sensitivity(speed_in, args);
  }
  sens.x = fpt_clamp(sens.x, 0, MACCEL_MAX_TOTAL_SENS);
  sens.y = fpt_clamp(sens.y, 0, MACCEL_MAX_TOTAL_SENS);
  dbg("scale x                    %s", fptoa(sens.x));
  dbg("scale y                    %s", fptoa(sens.y));

  fpt dx_out = fpt_mul(dx, sens.x);
  fpt dy_out = fpt_mul(dy, sens.y);

  dx_out = fpt_add(dx_out, carry->x);
  dy_out = fpt_add(dy_out, carry->y);

  dbg("out: x                     %s", fptoa(dx_out));
  dbg("out: y                     %s", fptoa(dy_out));

  *x = fpt_toint(dx_out);
  *y = fpt_toint(dy_out);

  dbg("out (int conversion)      (%d, %d)", *x, *y);

  carry->x = fpt_sub(dx_out, fpt_fromint(*x));
  carry->y = fpt_sub(dy_out, fpt_fromint(*y));
}

/*
 * Convenience wrappers: prepare on the fly. The kernel input path uses the
 * cached prepared configuration instead; these keep the userspace tests and
 * any single-shot caller simple.
 */
static inline void f_accelerate_ctx(int *x, int *y, fpt time_interval_ms,
                                    struct accel_args args,
                                    struct accel_carry *carry) {
  struct prepared_accel_args prepared = prepare_accel_args(args);
  f_accelerate_prepared(x, y, time_interval_ms, &prepared, carry);
}

static inline void f_accelerate(int *x, int *y, fpt time_interval_ms,
                                struct accel_args args) {
  static struct accel_carry carry;
  f_accelerate_ctx(x, y, time_interval_ms, args, &carry);
}

#endif
