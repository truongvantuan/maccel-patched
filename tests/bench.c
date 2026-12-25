/*
 * Microbenchmark for the maccel report path (userspace build of the driver
 * headers). Report cost per mouse report, and the resulting CPU load at
 * 1000 Hz and 8000 Hz polling.
 *
 * Build:
 *   gcc -O3 -march=native -DFIXEDPT_BITS=64 -I driver -o bench tests/bench.c -lm
 */

#include "accel.h"
#include "fixedptc.h"
#include <stdio.h>
#include <time.h>

static double now_seconds(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

#define ITERATIONS 2000000

static struct accel_args make_args(enum accel_mode mode) {
  struct accel_args args = {
      .sens_mult = fpt_rconst(0.91),
      .yx_ratio = FIXEDPT_ONE,
      .input_dpi = fpt_fromint(1600),
      .angle_rotation_deg = 0,
      .tag = mode,
  };
  switch (mode) {
  case linear:
    args.args.linear = (struct linear_curve_args){.accel = fpt_rconst(0.15),
                                                  .offset = 0,
                                                  .output_cap =
                                                      fpt_rconst(3.9)};
    break;
  case natural:
    args.args.natural = (struct natural_curve_args){.decay_rate =
                                                        fpt_rconst(0.1),
                                                    .offset = fpt_rconst(2),
                                                    .limit = fpt_rconst(1.5)};
    break;
  case synchronous:
    args.args.synchronous =
        (struct synchronous_curve_args){.gamma = fpt_rconst(0.8),
                                        .smooth = fpt_rconst(0.5),
                                        .motivity = fpt_rconst(1.5),
                                        .sync_speed = fpt_fromint(32)};
    break;
  case synchronous_gain:
    args.args.synchronous_gain = (struct synchronous_gain_curve_args){
        .gamma = fpt_rconst(0.8),
        .smooth = fpt_rconst(0.5),
        .motivity = fpt_rconst(1.5),
        .sync_speed = fpt_fromint(32)};
    break;
  case lut:
    LUT_TABLE_X[0] = fpt_rconst(0);
    LUT_TABLE_Y[0] = fpt_rconst(0.5);
    LUT_TABLE_X[1] = fpt_rconst(10);
    LUT_TABLE_Y[1] = fpt_rconst(0.75);
    LUT_TABLE_X[2] = fpt_rconst(50);
    LUT_TABLE_Y[2] = fpt_rconst(1.5);
    LUT_TABLE_X[3] = fpt_rconst(500);
    LUT_TABLE_Y[3] = fpt_rconst(2.5);
    LUT_COUNT_X = 4;
    LUT_COUNT_Y = 4;
    break;
  default:
    break;
  }
  return args;
}

static double measure(struct accel_args args, int dx, int dy) {
  const fpt ms = fpt_fromint(1);
  struct accel_carry carry = {0};
  volatile long long total = 0;

  /* Warm up caches/branch predictors. */
  for (int i = 0; i < 1000; i++) {
    int x = dx;
    int y = dy;
    f_accelerate_ctx(&x, &y, ms, args, &carry);
    total += x;
  }

  const double start = now_seconds();
  for (int i = 0; i < ITERATIONS; i++) {
    int x = dx;
    int y = dy;
    f_accelerate_ctx(&x, &y, ms, args, &carry);
    total += x;
  }
  const double elapsed = now_seconds() - start;
  (void)total;
  return elapsed * 1e9 / ITERATIONS;
}

static double measure_prepared(struct accel_args args, int dx, int dy) {
  const fpt ms = fpt_fromint(1);
  struct prepared_accel_args prepared = prepare_accel_args(args);
  struct accel_carry carry = {0};
  volatile long long total = 0;

  for (int i = 0; i < 1000; i++) {
    int x = dx;
    int y = dy;
    f_accelerate_prepared(&x, &y, ms, &prepared, &carry);
    total += x;
  }

  const double start = now_seconds();
  for (int i = 0; i < ITERATIONS; i++) {
    int x = dx;
    int y = dy;
    f_accelerate_prepared(&x, &y, ms, &prepared, &carry);
    total += x;
  }
  const double elapsed = now_seconds() - start;
  (void)total;
  return elapsed * 1e9 / ITERATIONS;
}

static void report(const char *label, double ns) {
  printf("%-34s %7.1f ns  %6.3f%% @1kHz  %6.3f%% @8kHz\n", label, ns,
         ns * 1000 / 1e7, ns * 8000 / 1e7);
}

int main(void) {
  char *values[8] = {"644245094",  "4294967296", "6871947673600", "0",
                     "0",          "16750372454", "2576980378",   "4294967296"};
  volatile fpt sink = 0;

  const double start = now_seconds();
  for (int i = 0; i < ITERATIONS; i++)
    for (int j = 0; j < 8; j++)
      sink += atofp(values[j]);
  const double parse_ns = (now_seconds() - start) * 1e9 / ITERATIONS;

  printf("maccel report path, %d iterations\n", ITERATIONS);
  report("8 x atofp (0.6.0 per report)", parse_ns);
  report("linear, 8x3 counts/report", measure(make_args(linear), 8, 3));
  report("linear, 1x1 counts/report", measure(make_args(linear), 1, 1));
  report("linear, 40x0 counts/report", measure(make_args(linear), 40, 0));
  report("natural, 8x3 counts/report", measure(make_args(natural), 8, 3));
  report("synchronous, 8x3 counts/report",
         measure(make_args(synchronous), 8, 3));
  printf("-- with the prepared (cached) configuration --\n");
  report("linear, prepared", measure_prepared(make_args(linear), 8, 3));
  report("natural, prepared", measure_prepared(make_args(natural), 8, 3));
  report("synchronous, prepared", measure_prepared(make_args(synchronous), 8, 3));
  /* Gain is prepared-only here: the unprepared path would rebuild its LUT
   * on every call, which the kernel path never does. */
  report("synchronous_gain, prepared",
         measure_prepared(make_args(synchronous_gain), 8, 3));
  report("lut, prepared", measure_prepared(make_args(lut), 8, 3));
  printf("(sink %lld)\n", (long long)sink);
  return 0;
}
