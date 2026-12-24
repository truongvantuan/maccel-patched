#ifndef __SPEED_H__
#define __SPEED_H__

#include "dbg.h"
#include "fixedptc.h"
#include "math.h"

/**
 * Track this to enable the UI to show the last noted input counts/ms
 * (speed). In the kernel it is read from the char device on another CPU
 * while reports update it, so use an atomic; userspace tests build without
 * kernel atomics.
 */
#ifdef __KERNEL__
#include <linux/atomic.h>
static atomic64_t LAST_INPUT_MOUSE_SPEED = ATOMIC64_INIT(0);
#define maccel_set_last_speed(v)                                               \
  atomic64_set(&LAST_INPUT_MOUSE_SPEED, (s64)(v))
#define maccel_get_last_speed() ((fpt)atomic64_read(&LAST_INPUT_MOUSE_SPEED))
#else
static fpt LAST_INPUT_MOUSE_SPEED = 0;
#define maccel_set_last_speed(v)                                               \
  do {                                                                         \
    LAST_INPUT_MOUSE_SPEED = (v);                                              \
  } while (0)
#define maccel_get_last_speed() (LAST_INPUT_MOUSE_SPEED)
#endif

/*
 * Fastest speed any real pointing device produces is on the order of a few
 * hundred counts/ms. Capping well above that keeps the squared terms in the
 * curve (and the DPI normalisation) inside 64-bit fixed point, so a corrupt
 * report cannot overflow the maths into a negative sensitivity.
 */
#define MACCEL_MAX_INPUT_SPEED fpt_rconst(16384.0)

static inline fpt input_speed(fpt dx, fpt dy, fpt time_ms) {
  if (time_ms <= 0) {
    maccel_set_last_speed(0);
    return 0;
  }

  fpt distance = magnitude((struct vector){dx, dy});

  if (distance == -1) {
    dbg("distance calculation failed: t = %s", fptoa(time_ms));
    maccel_set_last_speed(0);
    return 0;
  }

  dbg("distance (in)              %s", fptoa(distance));

  fpt speed = fpt_div(distance, time_ms);
  if (speed < 0)
    speed = 0;
  if (speed > MACCEL_MAX_INPUT_SPEED)
    speed = MACCEL_MAX_INPUT_SPEED;
  maccel_set_last_speed(speed);

  dbg("time interval              %s", fptoa(time_ms));
  dbg("speed (in)                 %s", fptoa(speed));

  return speed;
}

#endif // !__SPEED_H__
