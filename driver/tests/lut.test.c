#include "../accel.h"
#include "test_utils.h"

static void lut_reset(void) {
  LUT_COUNT_X = 0;
  LUT_COUNT_Y = 0;
}

static void lut_set(const fpt *xs, const fpt *ys, unsigned int n) {
  unsigned int i;

  for (i = 0; i < n && i < LUT_MAX_POINTS; i++) {
    LUT_TABLE_X[i] = xs[i];
    LUT_TABLE_Y[i] = ys[i];
  }
  LUT_COUNT_X = n;
  LUT_COUNT_Y = n;
}

static const fpt LUT_XS[] = {fpt_rconst(0), fpt_rconst(50), fpt_rconst(100),
                             fpt_rconst(120), fpt_rconst(400)};
static const fpt LUT_YS[] = {fpt_rconst(0.09), fpt_rconst(0.09),
                             fpt_rconst(0.17), fpt_rconst(0.25),
                             fpt_rconst(0.25)};
#define LUT_N (sizeof(LUT_XS) / sizeof(LUT_XS[0]))

#if FIXEDPT_BITS == 64
#define LUT_TOL fpt_rconst(0.0001)
#else
#define LUT_TOL fpt_rconst(0.002)
#endif

static fpt lut_eval_at(fpt speed) {
  struct prepared_lut_curve_args prepared;

  prepare_lut_curve_args_into(&prepared);
  return __prepared_lut_sens_fun(speed, &prepared);
}

TEST mode_ordinals_include_lut_at_five(void) {
  ASSERT_EQ(0, linear);
  ASSERT_EQ(1, natural);
  ASSERT_EQ(2, synchronous);
  ASSERT_EQ(3, no_accel);
  ASSERT_EQ(4, synchronous_gain);
  ASSERT_EQ(5, lut);
  PASS();
}

TEST empty_table_is_identity(void) {
  lut_reset();
  ASSERT_EQ(FIXEDPT_ONE, lut_eval_at(fpt_fromint(10)));
  ASSERT_EQ(FIXEDPT_ONE, lut_eval_at(fpt_fromint(1000)));
  PASS();
}

TEST single_point_is_constant(void) {
  const fpt xs[] = {fpt_rconst(10)};
  const fpt ys[] = {fpt_rconst(0.37)};

  lut_set(xs, ys, 1);
  ASSERT_EQ(fpt_rconst(0.37), lut_eval_at(0));
  ASSERT_EQ(fpt_rconst(0.37), lut_eval_at(fpt_fromint(10)));
  ASSERT_EQ(fpt_rconst(0.37), lut_eval_at(fpt_fromint(1000)));
  PASS();
}

TEST points_and_midpoints_interpolate(void) {
  struct prepared_lut_curve_args prepared;

  lut_set(LUT_XS, LUT_YS, LUT_N);
  prepare_lut_curve_args_into(&prepared);
  ASSERT_EQ(LUT_N, prepared.count);
  for (unsigned int i = 0; i < LUT_N; i++) {
    ASSERT(fpt_abs(__prepared_lut_sens_fun(LUT_XS[i], &prepared) - LUT_YS[i]) <=
           LUT_TOL);
  }
  /* Halfway 50..100 and quarter into 100..120. */
  ASSERT(fpt_abs(lut_eval_at(fpt_rconst(75)) - fpt_rconst(0.13)) <= LUT_TOL);
  ASSERT(fpt_abs(lut_eval_at(fpt_rconst(105)) - fpt_rconst(0.19)) <= LUT_TOL);
  /* Flat segments stay flat. */
  ASSERT(fpt_abs(lut_eval_at(fpt_rconst(25)) - fpt_rconst(0.09)) <= LUT_TOL);
  ASSERT(fpt_abs(lut_eval_at(fpt_rconst(200)) - fpt_rconst(0.25)) <= LUT_TOL);
  PASS();
}

TEST outside_range_holds_edges(void) {
  lut_set(LUT_XS, LUT_YS, LUT_N);
  ASSERT(fpt_abs(lut_eval_at(fpt_rconst(-5)) - LUT_YS[0]) <= LUT_TOL);
  ASSERT(fpt_abs(lut_eval_at(0) - LUT_YS[0]) <= LUT_TOL);
  ASSERT(fpt_abs(lut_eval_at(fpt_rconst(401)) - LUT_YS[LUT_N - 1]) <=
         LUT_TOL);
  ASSERT(fpt_abs(lut_eval_at(fpt_fromint(1000)) - LUT_YS[LUT_N - 1]) <=
         LUT_TOL);
  PASS();
}

TEST unsorted_rows_are_sorted(void) {
  const fpt xs[] = {fpt_rconst(100), fpt_rconst(0), fpt_rconst(50)};
  const fpt ys[] = {fpt_rconst(0.20), fpt_rconst(0.10), fpt_rconst(0.15)};
  struct prepared_lut_curve_args prepared;

  lut_set(xs, ys, 3);
  prepare_lut_curve_args_into(&prepared);
  ASSERT_EQ((unsigned int)3, prepared.count);
  ASSERT_EQ(0, prepared.x[0]);
  ASSERT_EQ(fpt_rconst(50), prepared.x[1]);
  ASSERT_EQ(fpt_rconst(100), prepared.x[2]);
  ASSERT(fpt_abs(lut_eval_at(fpt_rconst(25)) - fpt_rconst(0.125)) <= LUT_TOL);
  ASSERT(fpt_abs(lut_eval_at(fpt_rconst(75)) - fpt_rconst(0.175)) <= LUT_TOL);
  PASS();
}

TEST duplicate_x_keeps_later_y_and_merges_near_points(void) {
  const fpt xs[] = {fpt_rconst(0), fpt_rconst(10), fpt_rconst(10),
                    fpt_rconst(20)};
  const fpt ys[] = {fpt_rconst(1), fpt_rconst(1), fpt_rconst(2),
                    fpt_rconst(2)};
  const fpt close_xs[] = {fpt_rconst(0), fpt_rconst(0.00005)};
  const fpt close_ys[] = {fpt_rconst(1), fpt_rconst(2)};
  struct prepared_lut_curve_args prepared;

  lut_set(xs, ys, 4);
  prepare_lut_curve_args_into(&prepared);
  ASSERT_EQ((unsigned int)3, prepared.count);
  ASSERT(fpt_abs(lut_eval_at(fpt_rconst(2.5)) - fpt_rconst(1.25)) <= LUT_TOL);
  ASSERT(fpt_abs(lut_eval_at(fpt_rconst(10)) - fpt_rconst(2)) <= LUT_TOL);
  ASSERT(fpt_abs(lut_eval_at(fpt_rconst(15)) - fpt_rconst(2)) <= LUT_TOL);

  lut_set(close_xs, close_ys, 2);
  prepare_lut_curve_args_into(&prepared);
  ASSERT_EQ((unsigned int)1, prepared.count);
  ASSERT(fpt_abs(lut_eval_at(fpt_fromint(100)) - fpt_rconst(2)) <= LUT_TOL);
  PASS();
}

TEST extreme_rows_are_clamped_and_finite(void) {
  /* 16385 > MACCEL_LUT_MAX_X and stays representable in Q16.16 too. */
  const fpt xs[] = {fpt_rconst(-5), fpt_fromint(16385)};
  const fpt ys[] = {fpt_rconst(-5), fpt_rconst(1000)};
  struct prepared_lut_curve_args prepared;

  lut_set(xs, ys, 2);
  prepare_lut_curve_args_into(&prepared);
  ASSERT_EQ((unsigned int)2, prepared.count);
  ASSERT_EQ(0, prepared.x[0]);
  ASSERT_EQ(fpt_rconst(16384), prepared.x[1]);
  ASSERT(fpt_abs(prepared.y[0] - fpt_rconst(0.01)) <= LUT_TOL);
  ASSERT(fpt_abs(prepared.y[1] - fpt_rconst(64)) <= LUT_TOL);
  ASSERT(lut_eval_at(0) > 0);
  ASSERT(lut_eval_at(fpt_rconst(16384)) <= fpt_rconst(64) + LUT_TOL);
  PASS();
}

TEST mismatched_counts_use_min_and_clamp_to_max(void) {
  struct prepared_lut_curve_args prepared;
  unsigned int i;

  for (i = 0; i < LUT_MAX_POINTS; i++) {
    LUT_TABLE_X[i] = fpt_fromint(i);
    LUT_TABLE_Y[i] = fpt_rconst(0.5);
  }
  LUT_COUNT_X = 4;
  LUT_COUNT_Y = 2;
  prepare_lut_curve_args_into(&prepared);
  ASSERT_EQ((unsigned int)2, prepared.count);

  LUT_COUNT_X = LUT_MAX_POINTS * 2;
  LUT_COUNT_Y = LUT_MAX_POINTS * 2;
  prepare_lut_curve_args_into(&prepared);
  ASSERT_EQ((unsigned int)LUT_MAX_POINTS, prepared.count);
  PASS();
}

TEST prepared_pipeline_uses_common_parameters(void) {
  struct accel_args args;
  struct prepared_accel_args prepared;
  struct prepared_lut_curve_args lut_prepared;

  lut_set(LUT_XS, LUT_YS, LUT_N);
  args = (struct accel_args){
      .sens_mult = fpt_rconst(2.0),
      .yx_ratio = fpt_rconst(1.25),
      .input_dpi = fpt_fromint(1600),
      .tag = lut,
      .args = (union __accel_args){.lut = (struct lut_curve_args){}},
  };
  prepare_accel_args_into(&args, &prepared);
  prepare_lut_curve_args_into(&lut_prepared);
  ASSERT_EQ(fpt_mul(__prepared_lut_sens_fun(fpt_rconst(75), &lut_prepared),
                    args.sens_mult),
            prepared_sensitivity(fpt_rconst(75), &prepared).x);
  ASSERT_EQ(fpt_mul(prepared_sensitivity(fpt_rconst(75), &prepared).x,
                    args.yx_ratio),
            prepared_sensitivity(fpt_rconst(75), &prepared).y);
  /* Unprepared convenience path agrees as well. */
  ASSERT_EQ(__prepared_lut_sens_fun(fpt_rconst(75), &lut_prepared),
            __lut_sens_fun(fpt_rconst(75), args.args.lut));
  PASS();
}

SUITE(lut_tests) {
  RUN_TEST(mode_ordinals_include_lut_at_five);
  RUN_TEST(empty_table_is_identity);
  RUN_TEST(single_point_is_constant);
  RUN_TEST(points_and_midpoints_interpolate);
  RUN_TEST(outside_range_holds_edges);
  RUN_TEST(unsorted_rows_are_sorted);
  RUN_TEST(duplicate_x_keeps_later_y_and_merges_near_points);
  RUN_TEST(extreme_rows_are_clamped_and_finite);
  RUN_TEST(mismatched_counts_use_min_and_clamp_to_max);
  RUN_TEST(prepared_pipeline_uses_common_parameters);
}

GREATEST_MAIN_DEFS();

int main(int argc, char **argv) {
  TEST_MAIN_BEGIN();
  RUN_SUITE(lut_tests);
  GREATEST_MAIN_END();
}
