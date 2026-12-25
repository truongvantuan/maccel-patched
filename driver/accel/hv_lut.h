#ifndef __ACCEL_HV_LUT_H_
#define __ACCEL_HV_LUT_H_

#include "../dbg.h"
#include "../fixedptc.h"
#include "../math.h"
#include "../speed.h"
#include "lut.h"

/*
 * Mode 6: separate horizontal/vertical look-up tables.
 *
 * This mirrors the Custom Curve 4 driver profile layout:
 *   - horizontal curve: LUT_X / LUT_Y (same format as mode 5)
 *   - vertical curve:   LUT_VX / LUT_VY
 *   - SPEED_METRIC:     0 = Independent, 1 = Euclidean, 2 = Max component
 *
 * In Independent mode the absolute horizontal and vertical normalized
 * speeds drive their respective curves. In Euclidean mode both curves are
 * driven by the magnitude of the input vector. In Max mode both curves are
 * driven by the larger component magnitude.
 *
 * The native Custom Curve driver clamps the speed used for curve lookup to
 * at least 0.01 counts/ms; keep that behavior here so zero/slow reports do
 * not evaluate the curve at a different point than the reference driver.
 */
enum speed_metric {
  SPEED_METRIC_INDEPENDENT = 0,
  SPEED_METRIC_EUCLIDEAN = 1,
  SPEED_METRIC_MAX = 2,
};

#define MACCEL_HV_MIN_SPEED fpt_rconst(0.01)

static fpt LUT_VX_TABLE[LUT_MAX_POINTS];
static fpt LUT_VY_TABLE[LUT_MAX_POINTS];
static unsigned int LUT_VX_COUNT;
static unsigned int LUT_VY_COUNT;

struct hv_lut_curve_args {
  enum speed_metric metric;
};

struct prepared_hv_lut_curve_args {
  enum speed_metric metric;
  struct prepared_lut_curve_args horizontal;
  struct prepared_lut_curve_args vertical;
};

static inline void
prepare_hv_lut_curve_args_into(struct prepared_hv_lut_curve_args *out,
                               enum speed_metric metric) {
  out->metric = metric;
  prepare_lut_table_into(&out->horizontal, LUT_TABLE_X, LUT_TABLE_Y,
                         LUT_COUNT_X, LUT_COUNT_Y);
  prepare_lut_table_into(&out->vertical, LUT_VX_TABLE, LUT_VY_TABLE,
                         LUT_VX_COUNT, LUT_VY_COUNT);
}

static inline struct prepared_hv_lut_curve_args
prepare_hv_lut_curve_args(enum speed_metric metric) {
  struct prepared_hv_lut_curve_args prepared;

  prepare_hv_lut_curve_args_into(&prepared, metric);
  return prepared;
}

static inline fpt hv_clamp_speed(fpt speed) {
  if (speed < MACCEL_HV_MIN_SPEED)
    return MACCEL_HV_MIN_SPEED;
  if (speed > MACCEL_MAX_INPUT_SPEED)
    return MACCEL_MAX_INPUT_SPEED;
  return speed;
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
