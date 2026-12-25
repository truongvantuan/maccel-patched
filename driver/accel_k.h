#ifndef _ACCELK_H_
#define _ACCELK_H_

#include "accel.h"
#include "accel/linear.h"
#include "accel/mode.h"
#include "fixedptc.h"
#include "linux/ktime.h"
#include "linux/seqlock.h"
#include "params.h"
#include "speed.h"
#include <linux/types.h>

/*
 * Everything that has to be remembered between two reports of one mouse:
 * the fractional carry, the timestamp of the previous report, and the
 * pointer to the REL_X/REL_Y values of the report currently being parsed.
 *
 * Upstream keeps all of this in file statics. That works for a single mouse
 * and falls apart with two: they share one timestamp and one carry, so the
 * second device's speed is measured against the first device's report and
 * the leftover fractions are added to the wrong cursor. Worse, the frame
 * pointers are shared across CPUs.
 */
struct maccel_runtime {
  struct accel_carry carry;
  u64 last_report_ns;
  bool primed;

  /* Pointers to the first REL_X/REL_Y event value of the frame. */
  int *x;
  int *y;

  /*
   * Per-frame sums of every REL_X/REL_Y event before SYN_REPORT. Some
   * devices emit several same-axis events in one report; accelerating the
   * summed movement once is correct, while upstream only saw the last one.
   */
  s64 sum_x;
  s64 sum_y;

  /* Synthetic cross-axis storage, used by angle rotation (>= 6.11). */
  bool injected_x;
  bool injected_y;
  int synthetic_x;
  int synthetic_y;
};

static inline void maccel_runtime_reset_frame(struct maccel_runtime *rt) {
  rt->x = NULL;
  rt->y = NULL;
  rt->sum_x = 0;
  rt->sum_y = 0;
  rt->injected_x = false;
  rt->injected_y = false;
  rt->synthetic_x = 0;
  rt->synthetic_y = 0;
}

static inline void maccel_runtime_init(struct maccel_runtime *rt) {
  rt->carry = (struct accel_carry){0};
  rt->last_report_ns = 0;
  rt->primed = false;
  maccel_runtime_reset_frame(rt);
}

/*
 * A dropped frame means the input core discarded events we never saw, so the
 * time since the last report and the leftover carry no longer describe the
 * movement. Start over instead of applying a bogus speed to the next frame.
 */
static inline void maccel_runtime_reset(struct maccel_runtime *rt) {
  rt->carry = (struct accel_carry){0};
  rt->primed = false;
  maccel_runtime_reset_frame(rt);
}

static struct accel_args parse_accel_args(void) {
  struct accel_args accel = {0};

  enum accel_mode mode = (enum accel_mode)PARAM_MODE;
  if (mode > hv_lut)
    mode = no_accel;
  accel.tag = mode;

  /* Already parsed and validated by the parameter layer: no string work. */
  accel.sens_mult = maccel_SENS_MULT;
  accel.yx_ratio = maccel_YX_RATIO;
  accel.input_dpi = maccel_INPUT_DPI;
  accel.angle_rotation_deg = maccel_ANGLE_ROTATION;

  switch (mode) {
  case synchronous_gain: {
    accel.args.synchronous_gain.gamma = maccel_SYNC_GAIN_GAMMA;
    accel.args.synchronous_gain.smooth = maccel_SYNC_GAIN_SMOOTH;
    accel.args.synchronous_gain.motivity = maccel_SYNC_GAIN_MOTIVITY;
    accel.args.synchronous_gain.sync_speed = maccel_SYNC_GAIN_SPEED;
    break;
  }
  case synchronous: {
    accel.args.synchronous.gamma = maccel_GAMMA;
    accel.args.synchronous.smooth = maccel_SMOOTH;
    accel.args.synchronous.motivity = maccel_MOTIVITY;
    accel.args.synchronous.sync_speed = maccel_SYNC_SPEED;
    break;
  }
  case natural: {
    accel.args.natural.decay_rate = maccel_DECAY_RATE;
    accel.args.natural.offset = maccel_OFFSET;
    accel.args.natural.limit = maccel_LIMIT;
    break;
  }
  case linear: {
    accel.args.linear.accel = maccel_ACCEL;
    accel.args.linear.offset = maccel_OFFSET;
    accel.args.linear.output_cap = maccel_OUTPUT_CAP;
    break;
  }
  case hv_lut: {
    accel.args.hv_lut.metric = (enum speed_metric)PARAM_SPEED_METRIC;
    accel.args.hv_lut.bias_mode = maccel_BIAS_MODE;
    accel.args.hv_lut.in_smooth = maccel_IN_SMOOTH;
    accel.args.hv_lut.out_smooth = maccel_OUT_SMOOTH;
    accel.args.hv_lut.smooth_hand = maccel_SMOOTH_HAND;
    accel.args.hv_lut.hand_axl_scale = maccel_HAND_AXL_SCALE;
    accel.args.hv_lut.hand_axl_cap = maccel_HAND_AXL_CAP;
    accel.args.hv_lut.hand_axl_mode = PARAM_HAND_AXL_MODE;
    accel.args.hv_lut.hand_axl_target = PARAM_HAND_AXL_TARGET;
    accel.args.hv_lut.dimension_target = PARAM_DIMENSION_TARGET;
    break;
  }
  case lut:
  case no_accel:
  default: {
  }
  };
  return accel;
}

/*
 * The prepared configuration is published under a seqlock so a report never
 * sees a half applied parameter set. `maccel set all` writes the parameters
 * one by one; without this a report in between could combine, say, the new
 * ACCEL with the old OUTPUT_CAP. Writers are rare, so readers just retry.
 */
static DEFINE_SEQLOCK(accel_args_lock);
static struct prepared_accel_args cached_args;
/*
 * Build slot for prepare_accel_args_into(). Parameter writes are serialized
 * by maccel_param_lock (params.h) and this runs only from those writes or
 * module init, so a single static slot avoids a ~3 KB stack frame in the
 * kernel (the LUT prepared table dominates the union).
 */
static struct prepared_accel_args next_cached_args;

static void refresh_cached_args(void) {
  struct accel_args raw = parse_accel_args();
  unsigned long flags;

  prepare_accel_args_into(&raw, &next_cached_args);
  write_seqlock_irqsave(&accel_args_lock, flags);
  cached_args = next_cached_args;
  write_sequnlock_irqrestore(&accel_args_lock, flags);
}

/*
 * Run one report against the published configuration directly under the
 * seqlock instead of copying the whole prepared union (the gain LUT makes it
 * over 800 bytes) onto the stack for every report. A parameter write is rare;
 * if one overlaps, undo the report's input/carry changes and retry so a
 * report still never computes from a torn snapshot.
 */
static inline void f_accelerate_cached(int *x, int *y, fpt millisecond,
                                       struct accel_carry *carry) {
  const int x_in = *x;
  const int y_in = *y;
  const struct accel_carry carry_in = *carry;
  unsigned int sequence;

  do {
    sequence = read_seqbegin(&accel_args_lock);
    *x = x_in;
    *y = y_in;
    *carry = carry_in;
    f_accelerate_prepared(x, y, millisecond, &cached_args, carry);
  } while (read_seqretry(&accel_args_lock, sequence));
}

#if FIXEDPT_BITS == 64
const fpt UNIT_PER_MS = fpt_rconst(1000000); // 1 million nanoseconds
#else
const fpt UNIT_PER_MS = fpt_rconst(1000); // 1 thousand microsends
#endif

/* Longest interval we believe; anything above is treated as idle. */
#define MACCEL_MAX_INTERVAL_NS 1000000000ULL
/* Shortest interval, so distance/time cannot overflow fixed point. */
#define MACCEL_MIN_INTERVAL_NS 100ULL

static inline void accelerate_ctx(int *x, int *y,
                                  struct maccel_runtime *rt) {
  const u64 now = ktime_get_ns();

  if (!rt->primed) {
    /* First report of this device: no interval to measure yet, pass it
     * through unchanged instead of inventing a speed from a huge delta. */
    rt->primed = true;
    rt->last_report_ns = now;
    return;
  }

  u64 delta_ns = now - rt->last_report_ns;
  rt->last_report_ns = now;

  if (delta_ns == 0)
    return; /* two reports within one clock tick; leave it exact */

  if (delta_ns < MACCEL_MIN_INTERVAL_NS)
    delta_ns = MACCEL_MIN_INTERVAL_NS;

  if (delta_ns > MACCEL_MAX_INTERVAL_NS)
    delta_ns = MACCEL_MAX_INTERVAL_NS;

#if FIXEDPT_BITS == 64
  /*
   * Exact for delta_ns <= 1 s: delta_ns << 32 fits unsigned 64-bit, and the
   * constant divide compiles to a multiply+shift instead of a 128-bit divide
   * on every report. Equal to fpt_div(fpt_fromint(delta_ns), UNIT_PER_MS).
   */
  fpt millisecond =
      (fpt)(((unsigned long long)delta_ns * (unsigned long long)FIXEDPT_ONE) /
            1000000ULL);
#else
  fpt millisecond = fpt_div(fpt_fromint((fptd)delta_ns), UNIT_PER_MS);
#endif

  dbg("ktime interval -> %lluns -> %sms", delta_ns, fptoa(millisecond));

  f_accelerate_cached(x, y, millisecond, &rt->carry);
}

static inline void accelerate(int *x, int *y) {
  static struct maccel_runtime legacy_runtime;
  accelerate_ctx(x, y, &legacy_runtime);
}

#endif // !_ACCELK_H_
