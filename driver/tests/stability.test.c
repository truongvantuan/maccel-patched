#include "../accel.h"
#include "test_utils.h"

/*
 * Regression tests for the local stability patch set.
 *
 * These cover the failure modes that are not reachable through the snapshot
 * tests: per-device state leakage, zero intervals, out of range parameters
 * and fixed point overflow.
 */

static struct accel_args linear_args(fpt sens_mult, fpt accel, fpt offset,
                                     fpt cap, fpt dpi) {
  struct linear_curve_args curve = {
      .accel = accel, .offset = offset, .output_cap = cap};
  struct accel_args args = {
      .sens_mult = sens_mult,
      .yx_ratio = FIXEDPT_ONE,
      .input_dpi = dpi,
      .angle_rotation_deg = 0,
      .tag = linear,
      .args = (union __accel_args){.linear = curve},
  };
  return args;
}

static struct accel_args default_args(void) {
  /* The tuned profile: 1600 DPI, linear, 1x -> ~3.9x cap at 0.6 sens. */
  return linear_args(fpt_rconst(0.6), fpt_rconst(0.15), 0, fpt_rconst(3.9),
                     fpt_fromint(1600));
}

/* A deterministic frame stream with both axes and varying magnitude. */
static const int FRAME_X[] = {1,  7,  0, 15, -3, 42, 2,  0, -18, 6,
                              2,  90, 4, 0,  11, -7, 33, 5, 1,   64};
static const int FRAME_Y[] = {0, 3,  -2, 0,  9,  1,  0, 22, 0,  -5,
                              4, -8, 12, 9,  0,  0,  2, 41, -1, 7};
#define FRAMES (int)(sizeof(FRAME_X) / sizeof(FRAME_X[0]))

static void run_frames(struct accel_carry *carry, int out_x[FRAMES],
                       int out_y[FRAMES]) {
  for (int i = 0; i < FRAMES; i++) {
    int x = FRAME_X[i];
    int y = FRAME_Y[i];
    f_accelerate_ctx(&x, &y, FIXEDPT_ONE, default_args(), carry);
    out_x[i] = x;
    out_y[i] = y;
  }
}

/*
 * Two mice must not see each other. Interleaving A and B through separate
 * carries has to produce exactly the same numbers as running each alone.
 */
TEST carry_is_per_device(void) {
  int ax[FRAMES], ay[FRAMES], bx[FRAMES], by[FRAMES];
  int inter_a_x[FRAMES], inter_a_y[FRAMES];

  struct accel_carry solo_a = {0};
  struct accel_carry solo_b = {0};
  run_frames(&solo_a, ax, ay);
  run_frames(&solo_b, bx, by);

  struct accel_carry a = {0};
  struct accel_carry b = {0};
  struct accel_carry shared = {0};
  int shared_x[FRAMES], shared_y[FRAMES];
  int shared_differs = 0;

  for (int i = 0; i < FRAMES; i++) {
    int x = FRAME_X[i];
    int y = FRAME_Y[i];
    f_accelerate_ctx(&x, &y, FIXEDPT_ONE, default_args(), &a);
    inter_a_x[i] = x;
    inter_a_y[i] = y;

    int bx2 = FRAME_X[i] * 3;
    int by2 = FRAME_Y[i] * 3;
    f_accelerate_ctx(&bx2, &by2, FIXEDPT_ONE, default_args(), &b);

    /* What upstream does: one carry for every device. */
    int sx = FRAME_X[i];
    int sy = FRAME_Y[i];
    f_accelerate_ctx(&sx, &sy, FIXEDPT_ONE, default_args(), &shared);
    shared_x[i] = sx;
    shared_y[i] = sy;
    int sx2 = FRAME_X[i] * 3;
    int sy2 = FRAME_Y[i] * 3;
    f_accelerate_ctx(&sx2, &sy2, FIXEDPT_ONE, default_args(), &shared);
    if (shared_x[i] != ax[i] || shared_y[i] != ay[i])
      shared_differs = 1;
  }

  for (int i = 0; i < FRAMES; i++) {
    ASSERT_EQm("device A output changed when B moved", ax[i], inter_a_x[i]);
    ASSERT_EQm("device A output changed when B moved", ay[i], inter_a_y[i]);
  }

  /* Sanity: the test can actually detect the bug it guards against. */
  ASSERTm("shared carry should corrupt the interleaved stream",
          shared_differs == 1);

  PASS();
}

TEST zero_interval_is_identity(void) {
  struct accel_carry carry = {0};
  int x = 17;
  int y = -9;
  f_accelerate_ctx(&x, &y, 0, default_args(), &carry);
  ASSERT_EQ(17, x);
  ASSERT_EQ(-9, y);
  PASS();
}

TEST negative_interval_is_identity(void) {
  struct accel_carry carry = {0};
  int x = 17;
  int y = -9;
  f_accelerate_ctx(&x, &y, -FIXEDPT_ONE, default_args(), &carry);
  ASSERT_EQ(17, x);
  ASSERT_EQ(-9, y);
  PASS();
}

/*
 * INPUT_DPI == 0 used to make the DPI normalization factor zero, which
 * multiplies every movement by zero: the pointer stops until the parameter
 * is fixed. It should fall back to the 1000 DPI baseline instead.
 */
TEST zero_input_dpi_does_not_freeze(void) {
  struct accel_carry fixed = {0};
  struct accel_carry broken = {0};

  int x_fixed = 20, y_fixed = 0;
  int x_broken = 20, y_broken = 0;
  const fpt ms = fpt_fromint(1);

  f_accelerate_ctx(&x_fixed, &y_fixed, ms,
                   linear_args(fpt_rconst(0.6), fpt_rconst(0.15), 0,
                               fpt_rconst(3.9), fpt_fromint(1000)),
                   &fixed);
  f_accelerate_ctx(&x_broken, &y_broken, ms,
                   linear_args(fpt_rconst(0.6), fpt_rconst(0.15), 0,
                               fpt_rconst(3.9), 0),
                   &broken);

  ASSERT_EQ(x_fixed, x_broken);
  ASSERTm("zero DPI must not zero the movement", x_broken > 0);
  PASS();
}

/* A cap below 1 used to produce gain = 1 - |cap - 1|, i.e. < 1 or negative. */
TEST output_cap_below_one_does_not_invert(void) {
  struct accel_carry carry = {0};
  int x = 60;
  int y = 0;
  f_accelerate_ctx(
      &x, &y, fpt_fromint(1),
      linear_args(FIXEDPT_ONE, fpt_rconst(0.3), 0, fpt_rconst(0.5),
                  fpt_fromint(1000)),
      &carry);
  ASSERTm("cap 0.5 must not slow the pointer below 1x", x >= 60);
  PASS();
}

/* Negative acceleration used to be able to reverse an axis. */
TEST negative_accel_does_not_invert(void) {
  struct accel_carry carry = {0};
  int x = 40;
  int y = 0;
  f_accelerate_ctx(
      &x, &y, fpt_fromint(1),
      linear_args(FIXEDPT_ONE, fpt_rconst(-5.0), 0, 0, fpt_fromint(1000)),
      &carry);
  ASSERTm("negative accel must move forward", x >= 40);
  PASS();
}

TEST zero_sens_mult_is_clamped(void) {
  struct accel_carry carry = {0};
  int x = 100;
  int y = 0;
  f_accelerate_ctx(
      &x, &y, fpt_fromint(1),
      linear_args(0, 0, 0, 0, fpt_fromint(1000)), &carry);
  ASSERTm("zero sens_mult must still move the pointer", x > 0);
  PASS();
}

/*
 * A corrupt or hostile device can report absurd deltas. Multiplying them
 * through the curve used to overflow the 64-bit fixed point value.
 */
TEST huge_input_is_clamped(void) {
  struct accel_carry carry = {0};
  int x = 2000000000;
  int y = -2000000000;
  f_accelerate_ctx(&x, &y, fpt_fromint(1),
                   linear_args(fpt_rconst(4), fpt_rconst(1), 0,
                               fpt_rconst(8), fpt_fromint(1000)),
                   &carry);
  ASSERTm("positive axis must stay positive", x > 0);
  ASSERTm("negative axis must stay negative", y < 0);
  PASS();
}

/* The curve itself must never exceed the documented 64x safety ceiling. */
TEST total_sensitivity_is_bounded(void) {
  for (fpt speed = 1; speed <= 4000; speed += 7) {
    const fpt ms = fpt_div(fpt_fromint(1), speed);
    struct accel_carry carry = {0};
    int x = 1000;
    int y = 0;
    f_accelerate_ctx(&x, &y, ms,
                     linear_args(fpt_rconst(16), fpt_rconst(128), 0,
                                 fpt_rconst(64), fpt_fromint(1000)),
                     &carry);
    ASSERTm("sensitivity exceeded the clamp", x <= 1000 * 64 + 64);
  }
  PASS();
}

SUITE(stability) {
  RUN_TEST(carry_is_per_device);
  RUN_TEST(zero_interval_is_identity);
  RUN_TEST(negative_interval_is_identity);
  RUN_TEST(zero_input_dpi_does_not_freeze);
  RUN_TEST(output_cap_below_one_does_not_invert);
  RUN_TEST(negative_accel_does_not_invert);
  RUN_TEST(zero_sens_mult_is_clamped);
  RUN_TEST(huge_input_is_clamped);
  RUN_TEST(total_sensitivity_is_bounded);
}

GREATEST_MAIN_DEFS();

int main(int argc, char **argv) {
  TEST_MAIN_BEGIN();
  RUN_SUITE(stability);
  GREATEST_MAIN_END();
}
