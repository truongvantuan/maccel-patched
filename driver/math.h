#ifndef _MATH_H_
#define _MATH_H_

#include "fixedptc.h"

struct vector {
  fpt x;
  fpt y;
};

/*
 * Fixed-point square root seeded from the operand's bit length.
 *
 * The generic fpt_sqrt() starts Newton at A/2 and runs one iteration per two
 * operand bits (up to ~20 fixed-point divides for the squared distances a
 * mouse report produces). Seeding from the integer log2 lands the first guess
 * within a factor of two of the root, so Newton's quadratic convergence needs
 * six iterations instead of ~20 for the same 32-bit fractional precision.
 * Non-positive inputs match fpt_sqrt(): 0 -> 0, negative -> -1.
 */
static inline fpt maccel_sqrt(fpt A) {
  if (A < 0)
    return -1;
  if (A == 0 || A == FIXEDPT_ONE)
    return A;

  const unsigned long long bits = (unsigned long long)A;
  const int msb = 63 - __builtin_clzll(bits);
  const int root_bits = (msb + FIXEDPT_FBITS) >> 1;
  fpt l = (fpt)(1ULL << root_bits);
  int i;

  for (i = 0; i < 6; i++)
    l = (l + fpt_div(A, l)) >> 1;
  return l;
}

static inline fpt magnitude(struct vector v) {
  /*
   * Single-axis frames are common at high report rates (and were measured
   * as the bulk of userspace bench cost); sqrt(x^2 + 0) is exactly |x|.
   */
  if (v.x == 0)
    return v.y < 0 ? -v.y : v.y;
  if (v.y == 0)
    return v.x < 0 ? -v.x : v.x;

  fpt x_square = fpt_mul(v.x, v.x);
  fpt y_square = fpt_mul(v.y, v.y);
  fpt x_square_plus_y_square = fpt_add(x_square, y_square);

  dbg("dx^2 (in)                  %s", fptoa(x_square));
  dbg("dy^2 (in)                  %s", fptoa(y_square));
  dbg("square modulus (in)        %s", fptoa(x_square_plus_y_square));

  return maccel_sqrt(x_square_plus_y_square);
}

static inline fpt minsd(fpt a, fpt b) { return (a < b) ? a : b; }

#endif // !_MATH_H_
