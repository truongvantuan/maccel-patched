#include "../accel.h"
#include "test_utils.h"

static int fpt_near(fpt actual, fpt expected, fpt tolerance) {
  return fpt_abs(actual - expected) <= tolerance;
}

static struct synchronous_gain_curve_args gain_test_args(void) {
  return (struct synchronous_gain_curve_args){
      .gamma = fpt_rconst(0.8),
      .smooth = fpt_rconst(0.5),
      .motivity = fpt_rconst(1.5),
      .sync_speed = fpt_rconst(32),
  };
}

TEST existing_mode_ordinals_preserved(void) {
  /* Modes 0-3 keep their upstream ids; Synchronous Gain is appended as 4. */
  ASSERT_EQ(0, linear);
  ASSERT_EQ(1, natural);
  ASSERT_EQ(2, synchronous);
  ASSERT_EQ(3, no_accel);
  ASSERT_EQ(4, synchronous_gain);
  PASS();
}

TEST matches_raw_accel_reference(void) {
  struct synchronous_gain_lut lut;
#if FIXEDPT_BITS == 64
  const fpt tolerance = fpt_rconst(0.0002);
#else
  const fpt tolerance = fpt_rconst(0.002);
#endif

  __synchronous_gain_lut_init(&lut, gain_test_args());

  ASSERT(fpt_near(__synchronous_gain_lut_lookup(fpt_rconst(0.125), &lut),
                  fpt_rconst(0.6666666668), tolerance));
  ASSERT(fpt_near(__synchronous_gain_lut_lookup(fpt_rconst(5), &lut),
                  fpt_rconst(0.6667458263), tolerance));
  ASSERT(fpt_near(__synchronous_gain_lut_lookup(fpt_rconst(32), &lut),
                  fpt_rconst(0.7544606092), tolerance));
  ASSERT(fpt_near(__synchronous_gain_lut_lookup(fpt_rconst(512), &lut),
                  fpt_rconst(1.4372989449), tolerance));
  ASSERT(fpt_near(__synchronous_gain_lut_lookup(fpt_rconst(1024), &lut),
                  fpt_rconst(1.4686379769), tolerance));
  PASS();
}

TEST clamps_sensitivity_below_first_point(void) {
  struct synchronous_gain_lut lut;

  __synchronous_gain_lut_init(&lut, gain_test_args());

  ASSERT_EQ(__synchronous_gain_lut_lookup(fpt_rconst(0.125), &lut),
            __synchronous_gain_lut_lookup(fpt_rconst(0.01), &lut));
  PASS();
}

TEST prepared_path_matches_lut(void) {
  struct synchronous_gain_curve_args args = gain_test_args();
  struct prepared_synchronous_gain_curve_args prepared =
      prepare_synchronous_gain_curve_args(args);
  struct accel_args accel_args = {
      .sens_mult = FIXEDPT_ONE,
      .yx_ratio = FIXEDPT_ONE,
      .input_dpi = fpt_fromint(1000),
      .tag = synchronous_gain,
      .args = (union __accel_args){.synchronous_gain = args},
  };
  struct prepared_accel_args prepared_args = prepare_accel_args(accel_args);

  ASSERT_EQ(__synchronous_gain_lut_lookup(fpt_rconst(32), &prepared.lut),
            __prepared_synchronous_gain_sens_fun(fpt_rconst(32), prepared));
  ASSERT_EQ(__prepared_synchronous_gain_sens_fun(fpt_rconst(32), prepared),
            prepared_sensitivity(fpt_rconst(32), prepared_args).x);
  PASS();
}

TEST is_a_separate_acceleration_mode(void) {
  struct accel_args gain_args = {
      .sens_mult = FIXEDPT_ONE,
      .yx_ratio = FIXEDPT_ONE,
      .tag = synchronous_gain,
      .args = (union __accel_args){.synchronous_gain = gain_test_args()},
  };
  struct accel_args legacy_args = {
      .sens_mult = FIXEDPT_ONE,
      .yx_ratio = FIXEDPT_ONE,
      .tag = synchronous,
      .args =
          (union __accel_args){
              .synchronous =
                  {
                      .gamma = fpt_rconst(0.8),
                      .smooth = fpt_rconst(0.5),
                      .motivity = fpt_rconst(1.5),
                      .sync_speed = fpt_rconst(32),
                  },
          },
  };
  struct vector gain = sensitivity(fpt_rconst(32), gain_args);
  struct vector legacy = sensitivity(fpt_rconst(32), legacy_args);

  ASSERT(fpt_near(gain.x, fpt_rconst(0.7544606092), fpt_rconst(0.0002)));
  ASSERT_EQ(FIXEDPT_ONE, legacy.x);
  PASS();
}

TEST invalid_params_are_sanitized(void) {
  struct accel_args args = {
      .sens_mult = FIXEDPT_ONE,
      .yx_ratio = FIXEDPT_ONE,
      .input_dpi = fpt_fromint(1000),
      .tag = synchronous_gain,
      .args =
          (union __accel_args){
              .synchronous_gain =
                  {
                      .gamma = 0,
                      .smooth = fpt_rconst(2.0),
                      .motivity = fpt_rconst(0.5),
                      .sync_speed = 0,
                  },
          },
  };

  sanitize_accel_args(&args);

  ASSERT(args.args.synchronous_gain.gamma > 0);
  ASSERT(args.args.synchronous_gain.smooth <= FIXEDPT_ONE);
  ASSERT(args.args.synchronous_gain.motivity > FIXEDPT_ONE);
  ASSERT(args.args.synchronous_gain.sync_speed > 0);
  /* And the sanitized curve still produces a finite, positive gain. */
  ASSERT(sensitivity(fpt_rconst(10), args).x > 0);
  PASS();
}

SUITE(synchronous_gain_tests) {
  RUN_TEST(existing_mode_ordinals_preserved);
  RUN_TEST(matches_raw_accel_reference);
  RUN_TEST(clamps_sensitivity_below_first_point);
  RUN_TEST(prepared_path_matches_lut);
  RUN_TEST(is_a_separate_acceleration_mode);
  RUN_TEST(invalid_params_are_sanitized);
}

GREATEST_MAIN_DEFS();

int main(int argc, char **argv) {
  TEST_MAIN_BEGIN();
  RUN_SUITE(synchronous_gain_tests);
  GREATEST_MAIN_END();
}
