#ifndef __ACCEL_HV_LUT_H_
#define __ACCEL_HV_LUT_H_

#include "../dbg.h"
#include "../fixedptc.h"
#include "../math.h"
#include "../speed.h"
#include "lut.h"

/*
 * Mode 6: separate horizontal/vertical look-up tables, plus the optional
 * Custom Curve profile stages recovered from the native ccmouaxl.sys driver:
 *   - BiasMode/BiasTable (geometric axis-sensitivity blending by angle)
 *   - input/output smoothing state filters (per-device)
 *   - hand-acceleration velocity/sensitivity modulation
 *   - Dimension direction-dependent sensitivity table
 *
 * Profiles with all of those disabled reduce to the original mode-6 path.
 */
enum speed_metric {
  SPEED_METRIC_INDEPENDENT = 0,
  SPEED_METRIC_EUCLIDEAN = 1,
  SPEED_METRIC_MAX = 2,
};

enum hand_axl_mode {
  HAND_AXL_MODE_DECELERATION = 0,
  HAND_AXL_MODE_ACCELERATION = 1,
};

enum hand_axl_target {
  HAND_AXL_TARGET_NONE = 0,
  HAND_AXL_TARGET_VELOCITY = 1,
  HAND_AXL_TARGET_SENSITIVITY = 2,
};

enum dimension_target {
  DIMENSION_TARGET_NONE = 0,
  DIMENSION_TARGET_VELOCITY = 1,
  DIMENSION_TARGET_SENSITIVITY = 2,
};

#define BIAS_TABLE_MAX_POINTS 128
#define DIMENSION_TABLE_MAX_POINTS 360
#define MACCEL_HV_MIN_SPEED fpt_rconst(0.01)
#define MACCEL_HV_MIN_DT_MS fpt_rconst(0.1)
#define MACCEL_HV_MAX_DT_MS fpt_rconst(100.0)
#define MACCEL_HV_SMOOTH_DECAY fpt_rconst(0.92)
#define MACCEL_HV_BIAS_ANGLE_SCALE fpt_rconst(80.85071109068284)
#define MACCEL_HV_DEG_PER_RAD fpt_rconst(57.29577951308232)

/* Raw parameter storage written by params.h callbacks. */
static fpt LUT_VX_TABLE[LUT_MAX_POINTS];
static fpt LUT_VY_TABLE[LUT_MAX_POINTS];
static unsigned int LUT_VX_COUNT;
static unsigned int LUT_VY_COUNT;
static fpt BIAS_TABLE[BIAS_TABLE_MAX_POINTS];
static unsigned int BIAS_COUNT;
static fpt DIMENSION_TABLE[DIMENSION_TABLE_MAX_POINTS];
static unsigned int DIMENSION_COUNT;

struct hv_lut_curve_args {
  fpt bias_mode;
  fpt in_smooth;
  fpt out_smooth;
  fpt smooth_hand;
  fpt hand_axl_scale;
  fpt hand_axl_cap;
  enum speed_metric metric;
  unsigned char hand_axl_mode;
  unsigned char hand_axl_target;
  unsigned char dimension_target;
};

struct prepared_hv_lut_curve_args {
  unsigned int generation;
  fpt bias_mode;
  fpt in_smooth;
  fpt out_smooth;
  fpt smooth_hand;
  fpt hand_axl_scale;
  fpt hand_axl_cap;
  enum speed_metric metric;
  unsigned char hand_axl_mode;
  unsigned char hand_axl_target;
  unsigned char dimension_target;
  fpt bias_table[BIAS_TABLE_MAX_POINTS];
  fpt dimension_table[DIMENSION_TABLE_MAX_POINTS];
  struct prepared_lut_curve_args horizontal;
  struct prepared_lut_curve_args vertical;
};

/* Per-device state for the stateful Custom Curve filters. */
struct hv_lut_state {
  unsigned int generation;
  fpt in_y[2];
  fpt in_s[2];
  fpt out_y[2];
  fpt out_s[2];
  fpt hand_y;
  fpt hand_s;
  fpt hand_speed;
  fpt hand_accel;
};

static unsigned int HV_PREPARE_GENERATION;

static inline void
hv_lut_sanitize_args(struct hv_lut_curve_args *args) {
  if (args->metric > SPEED_METRIC_MAX)
    args->metric = SPEED_METRIC_EUCLIDEAN;
  args->bias_mode = lut_clamp_value(args->bias_mode, 0, FIXEDPT_ONE);
  args->in_smooth = lut_clamp_value(args->in_smooth, fpt_rconst(-16.0), 0);
  args->out_smooth = lut_clamp_value(args->out_smooth, fpt_rconst(-16.0), 0);
  args->smooth_hand = lut_clamp_value(args->smooth_hand, fpt_rconst(-16.0), 0);
  args->hand_axl_scale =
      lut_clamp_value(args->hand_axl_scale, fpt_rconst(-16.0), fpt_rconst(16.0));
  args->hand_axl_cap = lut_clamp_value(args->hand_axl_cap, 0, fpt_rconst(16.0));
  if (args->hand_axl_mode > HAND_AXL_MODE_ACCELERATION)
    args->hand_axl_mode = HAND_AXL_MODE_DECELERATION;
  if (args->hand_axl_target > HAND_AXL_TARGET_SENSITIVITY)
    args->hand_axl_target = HAND_AXL_TARGET_NONE;
  if (args->dimension_target > DIMENSION_TARGET_SENSITIVITY)
    args->dimension_target = DIMENSION_TARGET_NONE;
}

static inline void
prepare_hv_lut_curve_args_into(struct prepared_hv_lut_curve_args *out,
                               const struct hv_lut_curve_args *args) {
  unsigned int i;
  const unsigned int bias_n =
      BIAS_COUNT == 0
          ? BIAS_TABLE_MAX_POINTS
          : (BIAS_COUNT > BIAS_TABLE_MAX_POINTS ? BIAS_TABLE_MAX_POINTS
                                                 : BIAS_COUNT);
  const unsigned int dim_n =
      DIMENSION_COUNT == 0
          ? DIMENSION_TABLE_MAX_POINTS
          : (DIMENSION_COUNT > DIMENSION_TABLE_MAX_POINTS
                 ? DIMENSION_TABLE_MAX_POINTS
                 : DIMENSION_COUNT);

  out->generation = ++HV_PREPARE_GENERATION;
  if (out->generation == 0)
    out->generation = ++HV_PREPARE_GENERATION;
  out->bias_mode = args->bias_mode;
  out->in_smooth = args->in_smooth;
  out->out_smooth = args->out_smooth;
  out->smooth_hand = args->smooth_hand;
  out->hand_axl_scale = args->hand_axl_scale;
  out->hand_axl_cap = args->hand_axl_cap;
  out->metric = args->metric;
  out->hand_axl_mode = args->hand_axl_mode;
  out->hand_axl_target = args->hand_axl_target;
  out->dimension_target = args->dimension_target;

  for (i = 0; i < BIAS_TABLE_MAX_POINTS; i++) {
    fpt value;
    if (BIAS_COUNT == 0)
      value = fpt_div(fpt_fromint((fpt)i), fpt_fromint(127));
    else
      value = BIAS_TABLE[i < bias_n ? i : bias_n - 1];
    out->bias_table[i] = lut_clamp_value(value, 0, FIXEDPT_ONE);
  }
  for (i = 0; i < DIMENSION_TABLE_MAX_POINTS; i++) {
    fpt value;
    if (DIMENSION_COUNT == 0)
      value = FIXEDPT_ONE;
    else
      value = DIMENSION_TABLE[i < dim_n ? i : dim_n - 1];
    out->dimension_table[i] =
        lut_clamp_value(value, 0, fpt_rconst(16.0));
  }

  prepare_lut_table_into(&out->horizontal, LUT_TABLE_X, LUT_TABLE_Y,
                         LUT_COUNT_X, LUT_COUNT_Y);
  prepare_lut_table_into(&out->vertical, LUT_VX_TABLE, LUT_VY_TABLE,
                         LUT_VX_COUNT, LUT_VY_COUNT);
}

static inline struct prepared_hv_lut_curve_args
prepare_hv_lut_curve_args(const struct hv_lut_curve_args *args) {
  struct prepared_hv_lut_curve_args prepared;

  prepare_hv_lut_curve_args_into(&prepared, args);
  return prepared;
}

static inline fpt hv_clamp_speed(fpt speed) {
  if (speed < MACCEL_HV_MIN_SPEED)
    return MACCEL_HV_MIN_SPEED;
  if (speed > MACCEL_MAX_INPUT_SPEED)
    return MACCEL_MAX_INPUT_SPEED;
  return speed;
}

static inline fpt hv_clamp_speed_raw(fpt speed) {
  if (speed < 0)
    return 0;
  if (speed > MACCEL_MAX_INPUT_SPEED)
    return MACCEL_MAX_INPUT_SPEED;
  return speed;
}

static inline fpt hv_exp_decay(fpt coeff, fpt dt_ms) {
  fpt x;

  if (coeff >= 0 || dt_ms <= 0)
    return FIXEDPT_ONE;
  x = fpt_mul(coeff, dt_ms);
  if (x <= fpt_rconst(-20.0))
    return 0;
  return fpt_exp(x);
}

static inline fpt hv_mul3(fpt a) { return fpt_mul(fpt_mul(a, a), a); }

static inline void hv_smooth2_update(fpt *y, fpt *s, fpt target, fpt alpha,
                                     fpt state_alpha,
                                     fpt state_decay) {
  const fpt old_y = *y;
  const fpt old_s = *s;
  const fpt new_y =
      fpt_add(fpt_mul(fpt_sub(fpt_add(old_s, old_y), target), alpha), target);
  const fpt new_s = fpt_add(
      fpt_mul(fpt_sub(fpt_sub(new_y, old_y), old_s), state_alpha),
      fpt_mul(old_s, state_decay));

  *y = new_y;
  *s = new_s;
}

/* Polynomial used by the native driver for atan2(|y|, |x|) in [0, pi/2]. */
static inline fpt hv_atan2_abs(fpt ax, fpt ay) {
  const fpt c0 = fpt_rconst(0.999999389515154);
  const fpt c1 = fpt_rconst(0.33326704793051015);
  const fpt c2 = fpt_rconst(0.19881987684137223);
  const fpt c3 = fpt_rconst(0.13484552639088235);
  const fpt c4 = fpt_rconst(0.08374767306958886);
  const fpt c5 = fpt_rconst(0.03684663633056371);
  const fpt c6 = fpt_rconst(0.00779043462328947);
  const fpt half_pi = fpt_rconst(1.5707963267948966);
  const int swapped = ax < ay;
  const fpt mn = swapped ? ax : ay;
  const fpt mx = swapped ? ay : ax;
  fpt ratio;
  fpt r2;
  fpt r4;
  fpt sr;
  fpt angle;

  if (mx == 0)
    return 0;
  ratio = fpt_div(mn, mx);
  r2 = fpt_mul(ratio, ratio);
  r4 = fpt_mul(r2, r2);
  sr = swapped ? -ratio : ratio;

  angle = fpt_add(fpt_mul(sr, c0), swapped ? half_pi : 0);
  angle = fpt_sub(angle, fpt_mul(fpt_mul(r2, sr), c1));
  angle = fpt_add(
      angle, fpt_mul(fpt_mul(fpt_sub(c2, fpt_mul(r2, c3)), r4), sr));
  {
    const fpt last_term =
        fpt_add(fpt_sub(c4, fpt_mul(r2, c5)), fpt_mul(r4, c6));
    angle = fpt_add(angle, fpt_mul(fpt_mul(fpt_mul(last_term, r4), sr), r4));
  }
  return angle;
}

static inline fpt hv_bias_table_lookup(const fpt *table, fpt angle) {
  fpt index_f = fpt_mul(angle, MACCEL_HV_BIAS_ANGLE_SCALE);
  const fpt last = fpt_fromint(BIAS_TABLE_MAX_POINTS - 1);
  unsigned int idx;
  fpt frac;

  if (index_f <= 0)
    return table[0];
  if (index_f >= last)
    return table[BIAS_TABLE_MAX_POINTS - 1];
  idx = (unsigned int)fpt_toint(index_f);
  if (idx >= BIAS_TABLE_MAX_POINTS - 1)
    return table[BIAS_TABLE_MAX_POINTS - 1];
  frac = fpt_sub(index_f, fpt_fromint((fpt)idx));
  return fpt_add(table[idx],
                 fpt_mul(fpt_sub(table[idx + 1], table[idx]), frac));
}

static inline fpt hv_geometric_blend(fpt sx, fpt sy, fpt weight) {
  fpt ln_x;
  fpt ln_y;
  fpt ln_target;

  if (sx <= 0 || sy <= 0)
    return sx;
  if (weight <= 0)
    return sx;
  if (weight >= FIXEDPT_ONE)
    return sy;
  ln_x = fpt_ln(sx);
  ln_y = fpt_ln(sy);
  ln_target = fpt_add(ln_x, fpt_mul(weight, fpt_sub(ln_y, ln_x)));
  return fpt_exp(ln_target);
}

static inline fpt hv_dimension_lookup(const fpt *table, fpt angle, int dx_neg,
                                      int dy_pos) {
  fpt deg = fpt_mul(angle, MACCEL_HV_DEG_PER_RAD);
  const fpt d180 = fpt_fromint(180);
  const fpt d360 = fpt_fromint(360);
  unsigned int idx;
  unsigned int next;
  fpt frac;

  if (dx_neg)
    deg = fpt_sub(d180, deg);
  if (dy_pos)
    deg = fpt_sub(d360, deg);
  if (deg >= d360)
    deg = fpt_sub(deg, d360);
  if (deg < 0)
    deg = fpt_add(deg, d360);
  idx = (unsigned int)fpt_toint(deg);
  if (idx >= DIMENSION_TABLE_MAX_POINTS)
    idx = DIMENSION_TABLE_MAX_POINTS - 1;
  next = idx == DIMENSION_TABLE_MAX_POINTS - 1 ? 0 : idx + 1;
  frac = fpt_sub(deg, fpt_fromint((fpt)idx));
  return fpt_add(table[idx],
                 fpt_mul(fpt_sub(table[next], table[idx]), frac));
}

/* Native state filter for the hand-acceleration detector. */
static inline fpt
hv_hand_factor(const struct prepared_hv_lut_curve_args *hv, fpt dx, fpt dy,
               fpt dt_ms, fpt inv_dt, struct hv_lut_state *state) {
  fpt alpha;
  fpt alpha2;
  fpt alpha4;
  fpt magnitude_speed;
  fpt filtered;
  fpt filtered_clamped;
  fpt delta;
  fpt accel;
  int apply;

  if (hv->hand_axl_target == HAND_AXL_TARGET_NONE)
    return FIXEDPT_ONE;

  alpha = hv_exp_decay(hv->smooth_hand, dt_ms);
  alpha2 = fpt_mul(alpha, alpha);
  alpha4 = fpt_mul(alpha2, alpha2);

  magnitude_speed =
      hv_clamp_speed_raw(fpt_mul(magnitude((struct vector){dx, dy}), inv_dt));
  hv_smooth2_update(&state->hand_y, &state->hand_s, magnitude_speed, alpha,
                    alpha2, MACCEL_HV_SMOOTH_DECAY);
  filtered = state->hand_y;
  filtered_clamped = filtered;
  if (filtered_clamped <= MACCEL_HV_MIN_SPEED)
    filtered_clamped = MACCEL_HV_MIN_SPEED;
  if (filtered_clamped > MACCEL_MAX_INPUT_SPEED)
    filtered_clamped = MACCEL_MAX_INPUT_SPEED;

  delta = fpt_mul(fpt_sub(filtered_clamped, state->hand_speed), inv_dt);
  accel = fpt_add(fpt_mul(fpt_sub(state->hand_accel, delta), alpha4), delta);
  state->hand_speed = filtered_clamped;
  state->hand_accel = accel;

  apply = hv->hand_axl_mode == HAND_AXL_MODE_DECELERATION ? accel < 0
                                                          : accel > 0;
  if (!apply || hv->hand_axl_scale == 0)
    return FIXEDPT_ONE;

  {
    const fpt scaled = fpt_mul(accel, hv->hand_axl_scale);
    const fpt sq = fpt_mul(scaled, scaled);
    const fpt level =
        fpt_div(fpt_add(fpt_mul(sq, hv->hand_axl_cap), FIXEDPT_ONE),
                fpt_add(sq, FIXEDPT_ONE));
    if (hv->hand_axl_scale < 0)
      return fpt_div(FIXEDPT_ONE, level);
    return level;
  }
}

static inline struct vector
prepared_hv_lut_process(const struct prepared_hv_lut_curve_args *hv, fpt dx,
                        fpt dy, fpt time_ms, struct hv_lut_state *state,
                        fpt sens_mult, fpt yx_ratio) {
  const fpt dt = lut_clamp_value(time_ms, MACCEL_HV_MIN_DT_MS, MACCEL_HV_MAX_DT_MS);
  const fpt inv_dt = fpt_div(FIXEDPT_ONE, dt);
  const fpt ax = fpt_abs(dx);
  const fpt ay = fpt_abs(dy);
  fpt speed_x;
  fpt speed_y;
  fpt dim_velocity_factor = FIXEDPT_ONE;
  fpt angle = 0;
  int have_angle = 0;
  int bias_active;
  fpt sx;
  fpt sy;

  if (state->generation != hv->generation) {
    *state = (struct hv_lut_state){0};
    state->generation = hv->generation;
  }

  if (hv->dimension_target == DIMENSION_TARGET_VELOCITY) {
    angle = hv_atan2_abs(ax, ay);
    have_angle = 1;
    dim_velocity_factor =
        hv_dimension_lookup(hv->dimension_table, angle, dx < 0, dy > 0);
  }

  if (hv->metric == SPEED_METRIC_INDEPENDENT) {
    speed_x = fpt_mul(fpt_mul(ax, inv_dt), dim_velocity_factor);
    speed_y = fpt_mul(fpt_mul(ay, inv_dt), dim_velocity_factor);
  } else if (hv->metric == SPEED_METRIC_MAX) {
    const fpt largest = ax > ay ? ax : ay;
    const fpt speed = fpt_mul(fpt_mul(largest, inv_dt), dim_velocity_factor);
    speed_x = speed;
    speed_y = speed;
  } else {
    const fpt speed = fpt_mul(
        fpt_mul(magnitude((struct vector){dx, dy}), inv_dt),
        dim_velocity_factor);
    speed_x = speed;
    speed_y = speed;
  }
  speed_x = hv_clamp_speed_raw(speed_x);
  speed_y = hv_clamp_speed_raw(speed_y);
  if (hv->metric == SPEED_METRIC_INDEPENDENT) {
    if (speed_x > speed_y)
      maccel_set_last_speed(speed_x);
    else
      maccel_set_last_speed(speed_y);
  } else {
    maccel_set_last_speed(speed_x);
  }

  if (hv->in_smooth != 0) {
    const fpt alpha = hv_exp_decay(hv->in_smooth, dt);
    const fpt alpha3 = hv_mul3(alpha);
    if (hv->metric == SPEED_METRIC_INDEPENDENT) {
      hv_smooth2_update(&state->in_y[0], &state->in_s[0], speed_x, alpha,
                        alpha3, MACCEL_HV_SMOOTH_DECAY);
      hv_smooth2_update(&state->in_y[1], &state->in_s[1], speed_y, alpha,
                        alpha3, MACCEL_HV_SMOOTH_DECAY);
      speed_x = state->in_y[0];
      speed_y = state->in_y[1];
    } else {
      hv_smooth2_update(&state->in_y[0], &state->in_s[0], speed_x, alpha,
                        alpha3, MACCEL_HV_SMOOTH_DECAY);
      speed_x = state->in_y[0];
      speed_y = speed_x;
    }
  }
  speed_x = hv_clamp_speed(speed_x);
  speed_y = hv_clamp_speed(speed_y);

  if (hv->hand_axl_target == HAND_AXL_TARGET_VELOCITY) {
    const fpt factor = hv_hand_factor(hv, dx, dy, dt, inv_dt, state);
    speed_x = fpt_mul(speed_x, factor);
    speed_y = fpt_mul(speed_y, factor);
  }

  sx = __prepared_lut_sens_fun(speed_x, &hv->horizontal);
  sy = __prepared_lut_sens_fun(speed_y, &hv->vertical);

  if (hv->hand_axl_target == HAND_AXL_TARGET_SENSITIVITY) {
    const fpt factor = hv_hand_factor(hv, dx, dy, dt, inv_dt, state);
    sx = fpt_mul(sx, factor);
    sy = fpt_mul(sy, factor);
  }

  bias_active = dx != 0 && dy != 0 && hv->bias_mode != 0;
  if ((bias_active || hv->dimension_target == DIMENSION_TARGET_SENSITIVITY) &&
      !have_angle) {
    angle = hv_atan2_abs(ax, ay);
    have_angle = 1;
  }
  if (bias_active) {
    const fpt weight = hv_bias_table_lookup(hv->bias_table, angle);
    const fpt blended = hv_geometric_blend(sx, sy, weight);
    sx = fpt_add(sx, fpt_mul(fpt_sub(blended, sx), hv->bias_mode));
    sy = fpt_add(sy, fpt_mul(fpt_sub(blended, sy), hv->bias_mode));
  }
  if (hv->dimension_target == DIMENSION_TARGET_SENSITIVITY) {
    const fpt factor =
        hv_dimension_lookup(hv->dimension_table, angle, dx < 0, dy > 0);
    sx = fpt_mul(sx, factor);
    sy = fpt_mul(sy, factor);
  }

  sx = fpt_mul(sx, sens_mult);
  sy = fpt_mul(fpt_mul(sy, sens_mult), yx_ratio);
  return (struct vector){sx, sy};
}

static inline void
hv_lut_apply_output_smoothing(const struct prepared_hv_lut_curve_args *hv,
                              fpt time_ms, struct hv_lut_state *state,
                              fpt *dx_out, fpt *dy_out) {
  fpt dt;
  fpt alpha;
  fpt alpha3;

  if (hv->out_smooth == 0)
    return;
  dt = lut_clamp_value(time_ms, MACCEL_HV_MIN_DT_MS, MACCEL_HV_MAX_DT_MS);
  alpha = hv_exp_decay(hv->out_smooth, dt);
  alpha3 = hv_mul3(alpha);
  hv_smooth2_update(&state->out_y[0], &state->out_s[0], *dx_out, alpha,
                    alpha3, MACCEL_HV_SMOOTH_DECAY);
  hv_smooth2_update(&state->out_y[1], &state->out_s[1], *dy_out, alpha,
                    alpha3, MACCEL_HV_SMOOTH_DECAY);
  *dx_out = state->out_y[0];
  *dy_out = state->out_y[1];
}

static inline struct vector
prepared_hv_lut_sensitivity(fpt speed_x, fpt speed_y,
                            const struct prepared_hv_lut_curve_args *hv,
                            fpt sens_mult, fpt yx_ratio) {
  fpt sens_x = __prepared_lut_sens_fun(speed_x, &hv->horizontal);
  fpt sens_y = __prepared_lut_sens_fun(speed_y, &hv->vertical);

  sens_x = fpt_mul(sens_x, sens_mult);
  sens_y = fpt_mul(fpt_mul(sens_y, sens_mult), yx_ratio);
  return (struct vector){sens_x, sens_y};
}

#endif // !__ACCEL_HV_LUT_H_
