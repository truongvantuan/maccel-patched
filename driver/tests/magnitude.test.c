#include "../accel.h"
#include "test_utils.h"

static fpt abs_fpt(fpt v) { return v < 0 ? -v : v; }

TEST axis_aligned_magnitude_is_exact(void) {
  const fpt values[] = {fpt_fromint(1),    fpt_rconst(0.5), fpt_rconst(7.25),
                        fpt_fromint(4096), fpt_rconst(160.125)};
  for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
    ASSERT_EQ(values[i], magnitude((struct vector){values[i], 0}));
    ASSERT_EQ(values[i], magnitude((struct vector){0, values[i]}));
    ASSERT_EQ(values[i], magnitude((struct vector){-values[i], 0}));
    ASSERT_EQ(values[i], magnitude((struct vector){0, -values[i]}));
  }
  ASSERT_EQ(0, magnitude((struct vector){0, 0}));
  PASS();
}

TEST diagonal_magnitude_matches_pythagoras(void) {
  /* 3-4-5 and scaled right triangles. */
  struct {
    int x, y;
    double expected;
  } cases[] = {{3, 4, 5.0},       {4, 3, 5.0},      {6, 8, 10.0},
               {5, 12, 13.0},     {40, 30, 50.0},   {8, 15, 17.0},
               {1, 1, 1.41421356}, {100, 0, 100.0}};
  const fpt tolerance = fpt_rconst(0.001);

  for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    fpt got = magnitude((struct vector){fpt_fromint(cases[i].x),
                                        fpt_fromint(cases[i].y)});
    fpt expected = fpt_rconst(cases[i].expected);
    ASSERT(fpt_abs(got - expected) <= tolerance);
  }
  PASS();
}

TEST diagonal_magnitude_is_sign_independent(void) {
  struct vector v = {fpt_fromint(7), fpt_fromint(5)};
  fpt expected = magnitude(v);
  ASSERT_EQ(expected, magnitude((struct vector){-v.x, v.y}));
  ASSERT_EQ(expected, magnitude((struct vector){v.x, -v.y}));
  ASSERT_EQ(expected, magnitude((struct vector){-v.x, -v.y}));
  PASS();
}

TEST sqrt_handles_edges(void) {
  ASSERT_EQ(0, maccel_sqrt(0));
  ASSERT_EQ(FIXEDPT_ONE, maccel_sqrt(FIXEDPT_ONE));
  ASSERT_EQ(-1, maccel_sqrt(-1));

  /*
   * Rounding the root to an integer moves its square by at most about
   * 2 * sqrt(A/2^32) fixed-point ulps; allow a relative bound plus slack.
   */
  const fpt inputs[] = {1,
                        2,
                        fpt_rconst(0.0625),
                        fpt_rconst(1.5),
                        fpt_rconst(28.5),
                        fpt_fromint(100),
                        fpt_fromint(4096)};
  for (unsigned i = 0; i < sizeof(inputs) / sizeof(inputs[0]); i++) {
    fpt r = maccel_sqrt(inputs[i]);
    ASSERT(r > 0);
    fpt sq = fpt_mul(r, r);
    fpt tolerance = (inputs[i] >> (FIXEDPT_FBITS - 4)) + 16;
    ASSERT(abs_fpt(sq - inputs[i]) <= tolerance);
  }
  PASS();
}

TEST sqrt_matches_reference_within_two_ulp(void) {
  unsigned long long state = 0x123456789abcdefULL;
  const unsigned long long spans[] = {1ULL << 20, 1ULL << 40, 1ULL << 60};

  for (int i = 0; i < 3000; i++) {
    state = state * 6364136223846793005ULL + 1442695040888963407ULL;
    const unsigned long long span = spans[i % 3];
    fpt A = (fpt)((state % span) + 16);
    fpt reference = fpt_sqrt(A);
    fpt got = maccel_sqrt(A);
    fpt diff = got > reference ? got - reference : reference - got;

    ASSERT(diff <= 2);
  }
  PASS();
}

SUITE(magnitude_tests) {
  RUN_TEST(axis_aligned_magnitude_is_exact);
  RUN_TEST(diagonal_magnitude_matches_pythagoras);
  RUN_TEST(diagonal_magnitude_is_sign_independent);
  RUN_TEST(sqrt_handles_edges);
  RUN_TEST(sqrt_matches_reference_within_two_ulp);
}

GREATEST_MAIN_DEFS();

int main(int argc, char **argv) {
  TEST_MAIN_BEGIN();
  RUN_SUITE(magnitude_tests);
  GREATEST_MAIN_END();
}
