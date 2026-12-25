#ifndef __ACCEL_LUT_H_
#define __ACCEL_LUT_H_

#include "../dbg.h"
#include "../fixedptc.h"

/*
 * Custom look-up table (LUT) acceleration, adapted from
 * AlexanderVanDamme/maccel feature/lut-mode and hardened for this tree.
 *
 * A table is up to LUT_MAX_POINTS (input speed, sensitivity) pairs.
 * Input speeds are counts/ms normalised to 1000 DPI (the same quantity
 * every other curve receives). Sensitivity is linearly interpolated
 * between points and held flat below the first / above the last point.
 *
 * Safety and performance:
 *  - Raw values arrive from the LUT_X/LUT_Y parameter callbacks in
 *    params.h under maccel_param_lock. prepare_lut_curve_args_into()
 *    clamps, sorts, merges near-duplicate X values and precomputes each
 *    segment's slope into the prepared configuration. Reports only read
 *    the immutable prepared table through the seqlock (accel_k.h), never
 *    the raw parameter arrays, so a concurrent sysfs write cannot tear
 *    a table being evaluated.
 *  - X is clamped to [0, MACCEL_MAX_INPUT_SPEED], Y to
 *    [MACCEL_LUT_MIN_Y, MACCEL_LUT_MAX_Y], so malformed rows degrade to
 *    a positive bounded curve instead of freezing or inverting the
 *    pointer. An empty table is identity (1.0).
 *  - Slopes are precomputed at parameter-write time (with a minimum X
 *    step so the division cannot overflow); the hot path is one bounded
 *    binary search (<= 7 iterations for 128 points) plus one multiply.
 */
#define LUT_MAX_POINTS 128

#define MACCEL_LUT_MAX_X fpt_rconst(16384.0)
#define MACCEL_LUT_MIN_Y fpt_rconst(0.01)
#define MACCEL_LUT_MAX_Y fpt_rconst(64.0)
/* Closer X points are merged (later Y wins); keeps precomputed slopes safe. */
#define MACCEL_LUT_MIN_X_STEP fpt_rconst(0.0001)

/*
 * Raw parameter storage written by the LUT_X / LUT_Y sysfs parameter
 * callbacks (params.h). A userspace test sets these directly.
 */
static fpt LUT_TABLE_X[LUT_MAX_POINTS];
static fpt LUT_TABLE_Y[LUT_MAX_POINTS];
static unsigned int LUT_COUNT_X;
static unsigned int LUT_COUNT_Y;

struct lut_curve_args {};

struct prepared_lut_curve_args {
  unsigned int count;
  fpt x[LUT_MAX_POINTS];
  fpt y[LUT_MAX_POINTS];
  /* slope[i] interpolates (x[i], y[i]) .. (x[i + 1], y[i + 1]). */
  fpt slope[LUT_MAX_POINTS - 1];
};

static inline fpt lut_clamp_value(fpt value, fpt low, fpt high) {
  if (value < low)
    return low;
  if (value > high)
    return high;
  return value;
}

static inline void
prepare_lut_table_into(struct prepared_lut_curve_args *out, const fpt *raw_x,
                       const fpt *raw_y, unsigned int count_x,
                       unsigned int count_y) {
  unsigned int n = count_x < count_y ? count_x : count_y;
  unsigned int i;

  out->count = 0;
  if (n == 0)
    return;
  if (n > LUT_MAX_POINTS)
    n = LUT_MAX_POINTS;

  /* Clamp raw rows into the local arrays (no stack copy of the table). */
  for (i = 0; i < n; i++) {
    out->x[i] = lut_clamp_value(raw_x[i], 0, MACCEL_LUT_MAX_X);
    out->y[i] = lut_clamp_value(raw_y[i], MACCEL_LUT_MIN_Y,
                                MACCEL_LUT_MAX_Y);
  }

  /* Insertion sort by X (<= 128 rows, runs only on parameter writes). */
  for (i = 1; i < n; i++) {
    const fpt key_x = out->x[i];
    const fpt key_y = out->y[i];
    unsigned int j = i;

    while (j > 0 && out->x[j - 1] > key_x) {
      out->x[j] = out->x[j - 1];
      out->y[j] = out->y[j - 1];
      j--;
    }
    out->x[j] = key_x;
    out->y[j] = key_y;
  }

  /*
   * Merge duplicate / nearly-equal X rows (later Y wins at the merged X),
   * ensuring every remaining segment has a safe positive width.
   */
  {
    unsigned int out_n = 0;

    for (i = 0; i < n; i++) {
      if (out_n > 0 &&
          out->x[i] - out->x[out_n - 1] < MACCEL_LUT_MIN_X_STEP) {
        out->y[out_n - 1] = out->y[i];
      } else {
        out->x[out_n] = out->x[i];
        out->y[out_n] = out->y[i];
        out_n++;
      }
    }

    out->count = out_n;
    for (i = 0; i + 1 < out_n; i++)
      out->slope[i] = fpt_div(out->y[i + 1] - out->y[i],
                              out->x[i + 1] - out->x[i]);
  }
}

static inline void
prepare_lut_curve_args_into(struct prepared_lut_curve_args *out) {
  prepare_lut_table_into(out, LUT_TABLE_X, LUT_TABLE_Y, LUT_COUNT_X,
                         LUT_COUNT_Y);
}

static inline struct prepared_lut_curve_args prepare_lut_curve_args(void) {
  struct prepared_lut_curve_args prepared;

  prepare_lut_curve_args_into(&prepared);
  return prepared;
}

static inline fpt
__prepared_lut_sens_fun(fpt input_speed,
                        const struct prepared_lut_curve_args *args) {
  const unsigned int n = args->count;
  unsigned int lo;
  unsigned int hi;

  if (n == 0)
    return FIXEDPT_ONE;
  if (input_speed <= args->x[0])
    return args->y[0];
  if (input_speed >= args->x[n - 1])
    return args->y[n - 1];

  /* Largest lo with x[lo] <= input_speed (< x[lo + 1]); bounded by n <= 128. */
  lo = 0;
  hi = n - 1;
  while (hi - lo > 1) {
    const unsigned int mid = lo + (hi - lo) / 2;
    if (args->x[mid] <= input_speed)
      lo = mid;
    else
      hi = mid;
  }

  dbg("lut: segment %u: (%s, %s) slope %s", lo, fptoa(args->x[lo]),
      fptoa(args->y[lo]), fptoa(args->slope[lo]));

  return fpt_add(args->y[lo],
                 fpt_mul(args->slope[lo], input_speed - args->x[lo]));
}

/* Unprepared convenience wrapper (userspace tests / single-shot callers). */
static inline fpt __lut_sens_fun(fpt input_speed, struct lut_curve_args args) {
  struct prepared_lut_curve_args prepared;

  (void)args;
  prepare_lut_curve_args_into(&prepared);
  return __prepared_lut_sens_fun(input_speed, &prepared);
}

#endif // !__ACCEL_LUT_H_
