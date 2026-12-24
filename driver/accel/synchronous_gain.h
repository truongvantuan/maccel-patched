#ifndef __ACCEL_SYNCHRONOUS_GAIN_H_
#define __ACCEL_SYNCHRONOUS_GAIN_H_

#include "../fixedptc.h"

/*
 * Synchronous Gain (upstream PR #119, adapted to the local prepared
 * configuration): the synchronous S-curve is treated as the slope of output
 * velocity and integrated, so the effective sensitivity is the running
 * average of the curve (Raw Accel parity). The integral is tabulated in a
 * logarithmically spaced lookup table that is rebuilt only when parameters
 * change; the hot path is one lookup plus interpolation.
 *
 * Upstream publishes its table through a private rwlock/mutex pair and a
 * thread-local cache for userspace. Locally the table lives in the prepared
 * configuration instead, so it inherits the seqlock publishing in accel_k.h
 * and needs no extra locking or global state.
 */
#define SYNCHRONOUS_GAIN_LUT_START -3
#define SYNCHRONOUS_GAIN_LUT_STOP 9
#define SYNCHRONOUS_GAIN_LUT_POINTS_PER_OCTAVE 8
#define SYNCHRONOUS_GAIN_LUT_POINTS_SHIFT 3
#define SYNCHRONOUS_GAIN_LUT_SIZE                                              \
  ((SYNCHRONOUS_GAIN_LUT_STOP - SYNCHRONOUS_GAIN_LUT_START) *                  \
       SYNCHRONOUS_GAIN_LUT_POINTS_PER_OCTAVE +                                \
   1)

struct synchronous_gain_curve_args {
  fpt gamma;
  fpt smooth;
  fpt motivity;
  fpt sync_speed;
};

struct synchronous_gain_lut {
  fpt velocity[SYNCHRONOUS_GAIN_LUT_SIZE];
};

struct prepared_synchronous_gain_curve_args {
  struct synchronous_gain_lut lut;
  /* Constant result for input_speed <= first table point (no divide). */
  fpt below_first_sens;
  /* Precomputed linear extrapolation above the top table point. */
  fpt top_slope;
  fpt top_intercept;
};

/*
 * Constants shared by every point of the LUT. Upstream PR #119 recomputes
 * these (including two logs and several divides) for each of the 194
 * trapezoid samples; they only depend on the parameters, so build them once
 * per parameter write.
 */
struct synchronous_gain_activation_params {
  fpt log_motivity;
  fpt gamma_const;
  fpt log_syncspeed;
  fpt sharpness;
  fpt sharpness_recip;
  fpt minimum_sens;
  fpt maximum_sens;
  fpt sync_speed;
  bool use_linear_clamp;
};

static inline fpt __synchronous_gain_ln(fpt value) {
  const fpt ln_two = fpt_rconst(0.69314718055994530942);
  int exponent = 0;

  if (value <= 0)
    return fpt_ln(value);
  while (value < FIXEDPT_ONE) {
    value <<= 1;
    exponent--;
  }
  return fpt_ln(value) + fpt_mul(fpt_fromint(exponent), ln_two);
}

static inline fpt __synchronous_gain_tanh(fpt value) {
#if FIXEDPT_BITS == 64
  const fpt saturation = fpt_fromint(10);
#else
  const fpt saturation = fpt_fromint(5);
#endif

  if (value >= saturation)
    return FIXEDPT_ONE;
  if (value <= -saturation)
    return -FIXEDPT_ONE;
  return fpt_tanh(value);
}

static inline struct synchronous_gain_activation_params
__synchronous_gain_prepare_activation(struct synchronous_gain_curve_args args) {
  const fpt log_motivity = __synchronous_gain_ln(args.motivity);
  const fpt sharpness = args.smooth == 0 ? fpt_rconst(16.0)
                                         : fpt_div(fpt_rconst(0.5), args.smooth);

  return (struct synchronous_gain_activation_params){
      .log_motivity = log_motivity,
      .gamma_const = fpt_div(args.gamma, log_motivity),
      .log_syncspeed = __synchronous_gain_ln(args.sync_speed),
      .sharpness = sharpness,
      .sharpness_recip = fpt_div(FIXEDPT_ONE, sharpness),
      .minimum_sens = fpt_div(FIXEDPT_ONE, args.motivity),
      .maximum_sens = args.motivity,
      .sync_speed = args.sync_speed,
      .use_linear_clamp = sharpness >= fpt_rconst(16.0),
  };
}

static inline fpt
__synchronous_gain_activation(
    fpt input_speed,
    const struct synchronous_gain_activation_params *params) {
  if (params->use_linear_clamp) {
    fpt log_space =
        fpt_mul(params->gamma_const,
                (__synchronous_gain_ln(input_speed) - params->log_syncspeed));

    if (log_space < -FIXEDPT_ONE)
      return params->minimum_sens;
    if (log_space > FIXEDPT_ONE)
      return params->maximum_sens;
    return fpt_exp(fpt_mul(log_space, params->log_motivity));
  }

  if (input_speed == params->sync_speed)
    return FIXEDPT_ONE;

  {
    fpt log_diff =
        __synchronous_gain_ln(input_speed) - params->log_syncspeed;

    if (log_diff > 0) {
      fpt log_space = fpt_mul(params->gamma_const, log_diff);
      fpt exponent =
          fpt_pow(__synchronous_gain_tanh(fpt_pow(log_space, params->sharpness)),
                  params->sharpness_recip);
      return fpt_exp(fpt_mul(exponent, params->log_motivity));
    } else {
      fpt log_space = fpt_mul(-params->gamma_const, log_diff);
      fpt exponent =
          -fpt_pow(__synchronous_gain_tanh(fpt_pow(log_space, params->sharpness)),
                   params->sharpness_recip);
      return fpt_exp(fpt_mul(exponent, params->log_motivity));
    }
  }
}

static inline fpt __synchronous_gain_pow2(int exponent) {
  if (exponent >= 0)
    return fpt_fromint(1 << exponent);
  return FIXEDPT_ONE >> -exponent;
}

static inline fpt __synchronous_gain_x(int index) {
  int octave = index / SYNCHRONOUS_GAIN_LUT_POINTS_PER_OCTAVE;
  int step = index % SYNCHRONOUS_GAIN_LUT_POINTS_PER_OCTAVE;
  fpt step_size =
      __synchronous_gain_pow2(SYNCHRONOUS_GAIN_LUT_START + octave -
                              SYNCHRONOUS_GAIN_LUT_POINTS_SHIFT);

  return fpt_mul(
      fpt_fromint(step + SYNCHRONOUS_GAIN_LUT_POINTS_PER_OCTAVE), step_size);
}

static inline void
__synchronous_gain_lut_init(struct synchronous_gain_lut *lut,
                            struct synchronous_gain_curve_args args) {
  const struct synchronous_gain_activation_params params =
      __synchronous_gain_prepare_activation(args);
  fpt sum = 0;
  fpt previous_x = 0;
  int i;

  for (i = 0; i < SYNCHRONOUS_GAIN_LUT_SIZE; i++) {
    fpt x = __synchronous_gain_x(i);
    /* Positive difference, division by 2 is exact in fixed point. */
    fpt interval = (x - previous_x) >> 1;

    sum += fpt_mul(
        __synchronous_gain_activation(previous_x + interval, &params),
        interval);
    sum += fpt_mul(__synchronous_gain_activation(x, &params), interval);
    lut->velocity[i] = sum;
    previous_x = x;
  }
}

/*
 * Table spans 2^-3 .. 2^9 counts/ms in eight pieces per octave. The octave
 * is the integer log2 of the speed, found with one bit scan instead of the
 * loop PR #119 used (up to 11 comparisons on every report). Since every
 * octave base is a power of two, the interpolation index is an exact shift
 * rather than another fixed-point divide.
 */
static inline int __synchronous_gain_lut_octave(fpt input_speed) {
  const unsigned long long bits = (unsigned long long)input_speed;
  const int msb = 63 - __builtin_clzll(bits);
  int exponent = msb - FIXEDPT_FBITS;

  if (exponent < SYNCHRONOUS_GAIN_LUT_START)
    exponent = SYNCHRONOUS_GAIN_LUT_START;
  if (exponent > SYNCHRONOUS_GAIN_LUT_STOP - 1)
    exponent = SYNCHRONOUS_GAIN_LUT_STOP - 1;
  return exponent;
}

/*
 * Linear extrapolation of the final table segment:
 *   sens(v) = slope + intercept / v   for v > top table speed.
 *
 * The reference implementation extrapolates by multiplying an index fraction
 * by the last segment delta; that overflows 32-bit fixed point at max device
 * speed. slope/intercept only depend on the LUT, so the prepared path stores
 * them and the hot path does not recompute two divides per report.
 */
static inline void
__synchronous_gain_top_line(const struct synchronous_gain_lut *lut,
                            fpt *slope_out, fpt *intercept_out) {
  const fpt top_speed = __synchronous_gain_pow2(SYNCHRONOUS_GAIN_LUT_STOP);
  const fpt top_step = __synchronous_gain_pow2(
      SYNCHRONOUS_GAIN_LUT_STOP - 1 - SYNCHRONOUS_GAIN_LUT_POINTS_SHIFT);
  const fpt last = lut->velocity[SYNCHRONOUS_GAIN_LUT_SIZE - 1];
  const fpt previous = lut->velocity[SYNCHRONOUS_GAIN_LUT_SIZE - 2];
  const fpt slope = fpt_div(last - previous, top_step);

  *slope_out = slope;
  *intercept_out = last - fpt_mul(slope, top_speed);
}

/* Interpolate inside the table range (first < speed <= top). */
static inline fpt
__synchronous_gain_lut_lookup_band(fpt input_speed,
                                   const struct synchronous_gain_lut *lut) {
  int exponent = __synchronous_gain_lut_octave(input_speed);
  fpt base = __synchronous_gain_pow2(exponent);
  fpt offset = input_speed - base;
  int shift = SYNCHRONOUS_GAIN_LUT_POINTS_SHIFT - exponent;
  fpt index_f = fpt_fromint((exponent - SYNCHRONOUS_GAIN_LUT_START) *
                            SYNCHRONOUS_GAIN_LUT_POINTS_PER_OCTAVE);
  int index;
  fpt velocity;

  if (shift >= 0)
    index_f += offset << shift;
  else
    index_f += offset >> -shift;

  index = fpt_toint(index_f);
  if (index > SYNCHRONOUS_GAIN_LUT_SIZE - 2)
    index = SYNCHRONOUS_GAIN_LUT_SIZE - 2;

  velocity = lut->velocity[index] +
             fpt_mul(index_f - fpt_fromint(index),
                     lut->velocity[index + 1] - lut->velocity[index]);
  return fpt_div(velocity, input_speed);
}

/* Generic lookup (userspace tests / unprepared callers). */
static inline fpt
__synchronous_gain_lut_lookup(fpt input_speed,
                              const struct synchronous_gain_lut *lut) {
  if (input_speed <= __synchronous_gain_pow2(SYNCHRONOUS_GAIN_LUT_START))
    /* Divide by 2^-3 is an exact multiply by 8. */
    return fpt_mul(lut->velocity[0],
                   fpt_fromint(1 << -SYNCHRONOUS_GAIN_LUT_START));

  if (input_speed > __synchronous_gain_pow2(SYNCHRONOUS_GAIN_LUT_STOP)) {
    fpt slope, intercept;

    __synchronous_gain_top_line(lut, &slope, &intercept);
    return fpt_add(slope, fpt_div(intercept, input_speed));
  }

  return __synchronous_gain_lut_lookup_band(input_speed, lut);
}

static inline struct prepared_synchronous_gain_curve_args
prepare_synchronous_gain_curve_args(struct synchronous_gain_curve_args args) {
  struct prepared_synchronous_gain_curve_args prepared;

  __synchronous_gain_lut_init(&prepared.lut, args);
  prepared.below_first_sens =
      fpt_mul(prepared.lut.velocity[0],
              fpt_fromint(1 << -SYNCHRONOUS_GAIN_LUT_START));
  __synchronous_gain_top_line(&prepared.lut, &prepared.top_slope,
                              &prepared.top_intercept);
  return prepared;
}

static inline fpt __prepared_synchronous_gain_sens_fun(
    fpt input_speed,
    const struct prepared_synchronous_gain_curve_args *args) {
  if (input_speed <= __synchronous_gain_pow2(SYNCHRONOUS_GAIN_LUT_START))
    return args->below_first_sens;

  if (input_speed > __synchronous_gain_pow2(SYNCHRONOUS_GAIN_LUT_STOP))
    return fpt_add(args->top_slope, fpt_div(args->top_intercept, input_speed));

  return __synchronous_gain_lut_lookup_band(input_speed, &args->lut);
}

static inline fpt __synchronous_gain_sens_fun(
    fpt input_speed, struct synchronous_gain_curve_args args) {
  struct prepared_synchronous_gain_curve_args prepared =
      prepare_synchronous_gain_curve_args(args);
  return __prepared_synchronous_gain_sens_fun(input_speed, &prepared);
}

#endif
