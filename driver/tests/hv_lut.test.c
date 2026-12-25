#include "../accel.h"
#include "test_utils.h"

static void hv_reset(void) {
  LUT_COUNT_X = 0;
  LUT_COUNT_Y = 0;
  LUT_VX_COUNT = 0;
  LUT_VY_COUNT = 0;
  BIAS_COUNT = 0;
  DIMENSION_COUNT = 0;
}

static int hv_close(int actual, int expected, int tolerance) {
  int diff = actual - expected;
  if (diff < 0)
    diff = -diff;
  return diff <= tolerance;
}

static void hv_set(const fpt *hx, const fpt *hy, unsigned int hn,
                   const fpt *vx, const fpt *vy, unsigned int vn) {
  unsigned int i;

  for (i = 0; i < hn && i < LUT_MAX_POINTS; i++) {
    LUT_TABLE_X[i] = hx[i];
    LUT_TABLE_Y[i] = hy[i];
  }
  for (i = 0; i < vn && i < LUT_MAX_POINTS; i++) {
    LUT_VX_TABLE[i] = vx[i];
    LUT_VY_TABLE[i] = vy[i];
  }
  LUT_COUNT_X = hn;
  LUT_COUNT_Y = hn;
  LUT_VX_COUNT = vn;
  LUT_VY_COUNT = vn;
}

static void hv_args(struct accel_args *args, enum speed_metric metric,
                    fpt sens_mult, fpt input_dpi, fpt yx_ratio) {
  memset(args, 0, sizeof(*args));
  args->tag = hv_lut;
  args->sens_mult = sens_mult;
  args->yx_ratio = yx_ratio;
  args->input_dpi = input_dpi;
  args->args.hv_lut.metric = metric;
}

static void hv_run(struct accel_args args, int dx, int dy, fpt time_ms,
                   int *out_x, int *out_y) {
  struct prepared_accel_args prepared = prepare_accel_args(args);
  struct accel_carry carry = {0, 0};
  int x = dx;
  int y = dy;

  f_accelerate_prepared(&x, &y, time_ms, &prepared, &carry);
  *out_x = x;
  *out_y = y;
}

static const fpt HX[] = {fpt_rconst(0), fpt_rconst(64)};
static const fpt HY[] = {fpt_rconst(0.5), fpt_rconst(1.5)};
static const fpt VX[] = {fpt_rconst(0), fpt_rconst(64)};
static const fpt VY[] = {fpt_rconst(2), fpt_rconst(6)};

TEST mode_ordinals_include_hv_lut_at_six(void) {
  ASSERT_EQ(0, linear);
  ASSERT_EQ(1, natural);
  ASSERT_EQ(2, synchronous);
  ASSERT_EQ(3, no_accel);
  ASSERT_EQ(4, synchronous_gain);
  ASSERT_EQ(5, lut);
  ASSERT_EQ(6, hv_lut);
  PASS();
}

TEST hv_empty_tables_are_identity(void) {
  struct accel_args args;
  int x, y;

  hv_reset();
  hv_args(&args, SPEED_METRIC_INDEPENDENT, FIXEDPT_ONE, fpt_fromint(1000),
          FIXEDPT_ONE);
  hv_run(args, 16, 32, fpt_fromint(1), &x, &y);
  ASSERT_EQ(16, x);
  ASSERT_EQ(32, y);
  PASS();
}

TEST hv_independent_uses_separate_axis_speeds(void) {
  struct accel_args args;
  int x, y;

  hv_set(HX, HY, 2, VX, VY, 2);
  hv_args(&args, SPEED_METRIC_INDEPENDENT, FIXEDPT_ONE, fpt_fromint(1000),
          FIXEDPT_ONE);
  hv_run(args, 16, 32, fpt_fromint(1), &x, &y);
  /* H(16) = 0.5 + 16/64 = 0.75 -> 12; V(32) = 2 + 4*32/64 = 4 -> 128. */
  ASSERT_EQ(12, x);
  ASSERT_EQ(128, y);
  PASS();
}

TEST hv_euclidean_uses_magnitude_for_both_curves(void) {
  struct accel_args args;
  int x, y;

  hv_set(HX, HY, 2, VX, VY, 2);
  hv_args(&args, SPEED_METRIC_EUCLIDEAN, FIXEDPT_ONE, fpt_fromint(1000),
          FIXEDPT_ONE);
  hv_run(args, 24, 32, fpt_fromint(1), &x, &y);
  /* magnitude = 40; H(40) = 1.125 -> 27; V(40) = 4.5 -> 144. */
  ASSERT_EQ(27, x);
  ASSERT_EQ(144, y);
  PASS();
}

TEST hv_max_metric_uses_larger_component(void) {
  struct accel_args args;
  int x, y;

  hv_set(HX, HY, 2, VX, VY, 2);
  hv_args(&args, SPEED_METRIC_MAX, FIXEDPT_ONE, fpt_fromint(1000),
          FIXEDPT_ONE);
  hv_run(args, 16, 32, fpt_fromint(1), &x, &y);
  /* max component = 32; H(32) = 1.0 -> 16; V(32) = 4 -> 128. */
  ASSERT_EQ(16, x);
  ASSERT_EQ(128, y);
  PASS();
}

TEST hv_dpi_normalization_and_sens_mult_cancel(void) {
  struct accel_args args;
  int x, y;

  hv_set(HX, HY, 2, VX, VY, 2);
  hv_args(&args, SPEED_METRIC_INDEPENDENT, fpt_rconst(1.6),
          fpt_fromint(1600), FIXEDPT_ONE);
  hv_run(args, 32, 64, fpt_fromint(1), &x, &y);
  /* normalized speeds 20,40; H(20)=0.8125, V(40)=4.5;
   * output = normalized * curve * 1.6 = raw * curve. */
  ASSERT_EQ(26, x);
  ASSERT_EQ(288, y);
  PASS();
}

TEST hv_yx_ratio_scales_vertical_output(void) {
  struct accel_args args;
  int x, y;

  hv_set(HX, HY, 2, VX, VY, 2);
  hv_args(&args, SPEED_METRIC_INDEPENDENT, FIXEDPT_ONE, fpt_fromint(1000),
          fpt_rconst(2.0));
  hv_run(args, 16, 32, fpt_fromint(1), &x, &y);
  ASSERT_EQ(12, x);
  ASSERT_EQ(256, y);
  PASS();
}

TEST hv_speed_is_clamped_to_reference_minimum(void) {
  const fpt xs[] = {fpt_rconst(0), fpt_rconst(0.01)};
  const fpt ys[] = {fpt_rconst(0.5), fpt_rconst(1.5)};
  struct accel_args args;
  int x, y;

  hv_set(xs, ys, 2, xs, ys, 2);
  hv_args(&args, SPEED_METRIC_INDEPENDENT, FIXEDPT_ONE, fpt_fromint(1000),
          FIXEDPT_ONE);
  hv_run(args, 1, 1, fpt_fromint(1000), &x, &y);
  /* raw speed 0.001 is clamped to 0.01 -> curve 1.5 -> int(1.5) = 1. */
  ASSERT_EQ(1, x);
  ASSERT_EQ(1, y);
  PASS();
}

TEST hv_negative_inputs_preserve_sign(void) {
  struct accel_args args;
  int x, y;

  hv_set(HX, HY, 2, VX, VY, 2);
  hv_args(&args, SPEED_METRIC_INDEPENDENT, FIXEDPT_ONE, fpt_fromint(1000),
          FIXEDPT_ONE);
  hv_run(args, -16, -32, fpt_fromint(1), &x, &y);
  ASSERT_EQ(-12, x);
  ASSERT_EQ(-128, y);
  PASS();
}

TEST hv_prepared_pipeline_matches_unprepared_sensitivity(void) {
  struct accel_args args;
  struct prepared_accel_args prepared;
  struct vector sens;

  hv_set(HX, HY, 2, VX, VY, 2);
  hv_args(&args, SPEED_METRIC_INDEPENDENT, FIXEDPT_ONE, fpt_fromint(1000),
          FIXEDPT_ONE);
  prepared = prepare_accel_args(args);
  sens = prepared_hv_lut_sensitivity(fpt_fromint(16), fpt_fromint(32),
                                     &prepared.args.hv_lut,
                                     prepared.sens_mult, prepared.yx_ratio);
  ASSERT(fpt_abs(sens.x - fpt_rconst(0.75)) <= fpt_rconst(0.0001));
  ASSERT(fpt_abs(sens.y - fpt_rconst(4.0)) <= fpt_rconst(0.0001));
  PASS();
}

TEST hv_tables_sort_merge_clamp_and_handle_mismatched_counts(void) {
  struct accel_args args;
  struct prepared_accel_args prepared;
  const fpt hx[] = {fpt_rconst(10), fpt_rconst(-5), fpt_rconst(0),
                    fpt_rconst(10.00005)};
  const fpt hy[] = {fpt_rconst(2), fpt_rconst(3), fpt_rconst(-1),
                    fpt_rconst(100)};
  unsigned int i;

  hv_reset();
  for (i = 0; i < 4; i++) {
    LUT_TABLE_X[i] = hx[i];
    LUT_TABLE_Y[i] = hy[i];
  }
  LUT_COUNT_X = 4;
  LUT_COUNT_Y = 4;
  hv_args(&args, SPEED_METRIC_INDEPENDENT, FIXEDPT_ONE, fpt_fromint(1000),
          FIXEDPT_ONE);
  prepared = prepare_accel_args(args);
  /* Rows sorted, X clamped to >=0, Y clamped to [0.01,64], near X merged. */
  ASSERT_EQ(2, prepared.args.hv_lut.horizontal.count);
  ASSERT_EQ(0, prepared.args.hv_lut.horizontal.x[0]);
  ASSERT(fpt_abs(prepared.args.hv_lut.horizontal.y[0] - fpt_rconst(0.01)) <
         fpt_rconst(0.0001));
  ASSERT(fpt_abs(prepared.args.hv_lut.horizontal.x[1] - fpt_rconst(10.00005)) <
         fpt_rconst(0.0001));
  ASSERT(fpt_abs(prepared.args.hv_lut.horizontal.y[1] - fpt_rconst(64)) <
         fpt_rconst(0.0001));

  /* Mismatched X/Y counts use the shorter table. */
  LUT_COUNT_X = 3;
  LUT_COUNT_Y = 2;
  prepared = prepare_accel_args(args);
  ASSERT_EQ(2, prepared.args.hv_lut.horizontal.count);
  PASS();
}

TEST hv_table_holds_last_sensitivity_beyond_last_point(void) {
  const fpt xs[] = {fpt_rconst(0), fpt_rconst(10)};
  const fpt ys[] = {fpt_rconst(0.5), fpt_rconst(1.5)};
  struct accel_args args;
  int x, y;

  hv_reset();
  hv_set(xs, ys, 2, xs, ys, 2);
  hv_args(&args, SPEED_METRIC_INDEPENDENT, FIXEDPT_ONE, fpt_fromint(1000),
          FIXEDPT_ONE);
  hv_run(args, 100, 200, fpt_fromint(1), &x, &y);
  /* Both axis speeds exceed the last X (10): both use the last Y (1.5). */
  ASSERT_EQ(150, x);
  ASSERT_EQ(300, y);
  PASS();
}

TEST hv_invalid_metric_falls_back_to_euclidean(void) {
  struct accel_args args;
  struct prepared_accel_args prepared;

  hv_reset();
  hv_args(&args, (enum speed_metric)99, FIXEDPT_ONE, fpt_fromint(1000),
          FIXEDPT_ONE);
  prepared = prepare_accel_args(args);
  ASSERT_EQ(SPEED_METRIC_EUCLIDEAN, prepared.args.hv_lut.metric);
  PASS();
}

TEST mode5_still_uses_single_euclidean_table_and_ignores_hv_tables(void) {
  const fpt xs[] = {fpt_rconst(0), fpt_rconst(64)};
  const fpt ys[] = {fpt_rconst(0.5), fpt_rconst(1.5)};
  const fpt vx[] = {fpt_rconst(0), fpt_rconst(64)};
  const fpt vy[] = {fpt_rconst(10), fpt_rconst(20)};
  struct accel_args args;
  struct prepared_accel_args prepared;
  struct accel_carry carry = {0, 0};
  int x = 24;
  int y = 32;

  hv_reset();
  hv_set(xs, ys, 2, vx, vy, 2);
  memset(&args, 0, sizeof(args));
  args.tag = lut;
  args.sens_mult = FIXEDPT_ONE;
  args.yx_ratio = FIXEDPT_ONE;
  args.input_dpi = fpt_fromint(1000);
  prepared = prepare_accel_args(args);
  f_accelerate_prepared(&x, &y, fpt_fromint(1), &prepared, &carry);
  /* Mode 5 uses Euclidean speed 40 with the single horizontal table:
   * H(40) = 1.125 -> (27, 36). The vertical table must be ignored. */
  ASSERT_EQ(27, x);
  ASSERT_EQ(36, y);
  PASS();
}


TEST hv_bias_blends_axis_sensitivities_by_direction(void) {
  struct accel_args args;
  struct prepared_accel_args prepared;
  struct accel_carry carry = {0};
  int x, y;

  hv_reset();
  hv_set(HX, HY, 1, VX, VY, 1);
  LUT_TABLE_X[0] = 0;
  LUT_TABLE_Y[0] = fpt_rconst(0.5);
  LUT_VX_TABLE[0] = 0;
  LUT_VY_TABLE[0] = fpt_rconst(2.0);
  hv_args(&args, SPEED_METRIC_EUCLIDEAN, FIXEDPT_ONE, fpt_fromint(1000),
          FIXEDPT_ONE);
  args.args.hv_lut.bias_mode = FIXEDPT_ONE;
  prepared = prepare_accel_args(args);

  x = 100;
  y = 100;
  f_accelerate_prepared(&x, &y, fpt_fromint(10), &prepared, &carry);
  /* 45 deg: linear bias weight 0.5; geometric blend sqrt(0.5*2)=1. */
  ASSERT(hv_close(x, 100, 1));
  ASSERT(hv_close(y, 100, 1));

  x = 50;
  y = 200;
  f_accelerate_prepared(&x, &y, fpt_fromint(10), &prepared, &carry);
  ASSERT(hv_close(x, 80, 1));
  ASSERT(hv_close(y, 322, 1));
  PASS();
}

TEST hv_dimension_scales_sensitivity_by_direction(void) {
  struct accel_args args;
  struct prepared_accel_args prepared;
  struct accel_carry carry = {0};
  int x, y;
  unsigned int i;

  hv_reset();
  hv_set(HX, HY, 1, VX, VY, 1);
  LUT_TABLE_X[0] = LUT_VX_TABLE[0] = 0;
  LUT_TABLE_Y[0] = LUT_VY_TABLE[0] = FIXEDPT_ONE;
  DIMENSION_COUNT = DIMENSION_TABLE_MAX_POINTS;
  for (i = 0; i < DIMENSION_TABLE_MAX_POINTS; i++)
    DIMENSION_TABLE[i] = (i == 0 || i == 90 || i == 180 || i == 270)
                             ? FIXEDPT_ONE
                             : fpt_rconst(0.9);
  hv_args(&args, SPEED_METRIC_EUCLIDEAN, FIXEDPT_ONE, fpt_fromint(1000),
          FIXEDPT_ONE);
  args.args.hv_lut.dimension_target = DIMENSION_TARGET_SENSITIVITY;
  prepared = prepare_accel_args(args);

  x = 100;
  y = 100;
  f_accelerate_prepared(&x, &y, fpt_fromint(10), &prepared, &carry);
  ASSERT(hv_close(x, 90, 1));
  ASSERT(hv_close(y, 90, 1));

  x = 0;
  y = 100;
  f_accelerate_prepared(&x, &y, fpt_fromint(10), &prepared, &carry);
  ASSERT_EQ(0, x);
  ASSERT(hv_close(y, 100, 1));
  PASS();
}

TEST hv_input_output_smoothing_and_hand_modulation(void) {
  static const int seq[][2] = {{200, 100}, {20, 10},  {100, 50},
                               {400, 200}, {50, 25},  {300, 150},
                               {20, 10},   {0, 0}};
  static const int expected_x[] = {159, 16, 80, 320, 40, 240, 16, 0};
  static const int expected_y[] = {119, 12, 60, 240, 30, 180, 12, 0};
  struct accel_args args;
  struct prepared_accel_args prepared;
  struct accel_carry carry = {0};
  unsigned int i;

  hv_reset();
  hv_set(HX, HY, 1, VX, VY, 1);
  LUT_TABLE_X[0] = LUT_VX_TABLE[0] = 0;
  LUT_TABLE_Y[0] = fpt_rconst(0.8);
  LUT_VY_TABLE[0] = fpt_rconst(1.2);
  hv_args(&args, SPEED_METRIC_EUCLIDEAN, FIXEDPT_ONE, fpt_fromint(1000),
          FIXEDPT_ONE);
  args.args.hv_lut.in_smooth = fpt_rconst(-0.03465735902799726);
  args.args.hv_lut.out_smooth = fpt_rconst(-0.34657359027997264);
  args.args.hv_lut.smooth_hand = fpt_rconst(-0.09495166856985553);
  args.args.hv_lut.hand_axl_scale = -FIXEDPT_ONE;
  args.args.hv_lut.hand_axl_cap = fpt_rconst(3.5);
  args.args.hv_lut.hand_axl_mode = HAND_AXL_MODE_DECELERATION;
  args.args.hv_lut.hand_axl_target = HAND_AXL_TARGET_VELOCITY;
  prepared = prepare_accel_args(args);

  for (i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
    int x = seq[i][0];
    int y = seq[i][1];
    f_accelerate_prepared(&x, &y, fpt_fromint(20), &prepared, &carry);
    ASSERT(hv_close(x, expected_x[i], 1));
    ASSERT(hv_close(y, expected_y[i], 1));
  }
  PASS();
}

TEST hv_profile_stage_args_are_sanitized_and_prepared(void) {
  struct accel_args args;
  struct prepared_accel_args prepared;

  hv_reset();
  hv_args(&args, SPEED_METRIC_EUCLIDEAN, FIXEDPT_ONE, fpt_fromint(1000),
          FIXEDPT_ONE);
  args.args.hv_lut.bias_mode = fpt_rconst(3.0);
  args.args.hv_lut.in_smooth = fpt_rconst(1.0);
  args.args.hv_lut.hand_axl_mode = 99;
  args.args.hv_lut.hand_axl_target = 99;
  args.args.hv_lut.dimension_target = 99;
  args.args.hv_lut.hand_axl_cap = fpt_rconst(100.0);
  prepared = prepare_accel_args(args);
  ASSERT(prepared.args.hv_lut.bias_mode == FIXEDPT_ONE);
  ASSERT(prepared.args.hv_lut.in_smooth == 0);
  ASSERT_EQ(HAND_AXL_MODE_DECELERATION,
            prepared.args.hv_lut.hand_axl_mode);
  ASSERT_EQ(HAND_AXL_TARGET_NONE, prepared.args.hv_lut.hand_axl_target);
  ASSERT_EQ(DIMENSION_TARGET_NONE, prepared.args.hv_lut.dimension_target);
  ASSERT(prepared.args.hv_lut.hand_axl_cap == fpt_rconst(16.0));
  /* Default tables are prepared when raw tables are empty. */
  ASSERT(prepared.args.hv_lut.bias_table[0] == 0);
  ASSERT(prepared.args.hv_lut.bias_table[127] == FIXEDPT_ONE);
  ASSERT(prepared.args.hv_lut.dimension_table[0] == FIXEDPT_ONE);
  ASSERT(prepared.args.hv_lut.dimension_table[359] == FIXEDPT_ONE);
  PASS();
}

SUITE(hv_lut_tests) {
  RUN_TEST(mode_ordinals_include_hv_lut_at_six);
  RUN_TEST(hv_empty_tables_are_identity);
  RUN_TEST(hv_independent_uses_separate_axis_speeds);
  RUN_TEST(hv_euclidean_uses_magnitude_for_both_curves);
  RUN_TEST(hv_max_metric_uses_larger_component);
  RUN_TEST(hv_dpi_normalization_and_sens_mult_cancel);
  RUN_TEST(hv_yx_ratio_scales_vertical_output);
  RUN_TEST(hv_speed_is_clamped_to_reference_minimum);
  RUN_TEST(hv_negative_inputs_preserve_sign);
  RUN_TEST(hv_prepared_pipeline_matches_unprepared_sensitivity);
  RUN_TEST(hv_tables_sort_merge_clamp_and_handle_mismatched_counts);
  RUN_TEST(hv_table_holds_last_sensitivity_beyond_last_point);
  RUN_TEST(hv_invalid_metric_falls_back_to_euclidean);
  RUN_TEST(mode5_still_uses_single_euclidean_table_and_ignores_hv_tables);
  RUN_TEST(hv_bias_blends_axis_sensitivities_by_direction);
  RUN_TEST(hv_dimension_scales_sensitivity_by_direction);
  RUN_TEST(hv_input_output_smoothing_and_hand_modulation);
  RUN_TEST(hv_profile_stage_args_are_sanitized_and_prepared);
}

GREATEST_MAIN_DEFS();

int main(int argc, char **argv) {
  TEST_MAIN_BEGIN();
  RUN_SUITE(hv_lut_tests);
  GREATEST_MAIN_END();
}
