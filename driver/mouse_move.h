#ifndef _MOUSE_MOVE_H_
#define _MOUSE_MOVE_H_

#include "accel_k.h"
#include "dbg.h"
#include "linux/input.h"
#include <linux/stddef.h>

#define NONE_EVENT_VALUE 0

/*
 * The REL_X/REL_Y values of the frame being assembled live inside the event
 * array that the input core passes to maccel_events(). These helpers keep
 * pointers to them in the per device runtime, never in a global, so two mice
 * cannot splice their axes together.
 */

static inline void rt_update_mouse_move(struct maccel_runtime *rt,
                                        struct input_value *value) {
  switch (value->code) {
  case REL_X:
    /*
     * Keep the first event's slot as the frame's output location and
     * accumulate every same-axis event into the runtime sum. Zero the raw
     * value so maccel_events()' zero-value compaction drops duplicates.
     */
    if (rt->x == NULL)
      rt->x = &value->value;
    rt->sum_x += value->value;
    value->value = NONE_EVENT_VALUE;
    break;
  case REL_Y:
    if (rt->y == NULL)
      rt->y = &value->value;
    rt->sum_y += value->value;
    value->value = NONE_EVENT_VALUE;
    break;
  default:
    dbg("bad movement input_value: (code, value) = (%d, %d)", value->code,
        value->value);
  }
}

/* Clamp the frame's accumulated movement the same way f_accelerate does. */
static inline int rt_clamp_sum(s64 sum) {
  if (sum > MACCEL_MAX_INPUT)
    return MACCEL_MAX_INPUT;
  if (sum < -MACCEL_MAX_INPUT)
    return -MACCEL_MAX_INPUT;
  return (int)sum;
}

static inline int rt_get_x(struct maccel_runtime *rt) {
  if (rt->x == NULL)
    return NONE_EVENT_VALUE;
  return rt_clamp_sum(rt->sum_x);
}

static inline int rt_get_y(struct maccel_runtime *rt) {
  if (rt->y == NULL)
    return NONE_EVENT_VALUE;
  return rt_clamp_sum(rt->sum_y);
}

static inline void rt_set_x(struct maccel_runtime *rt, int value) {
  if (rt->x == NULL)
    return;
  *rt->x = value;
}

static inline void rt_set_y(struct maccel_runtime *rt, int value) {
  if (rt->y == NULL)
    return;
  *rt->y = value;
}

/*
 * When rotation is active and one axis is missing from the frame,
 * point the missing axis to synthetic storage so f_accelerate can
 * write the rotated component into it.
 */
static inline void rt_ensure_axes_for_rotation(struct maccel_runtime *rt) {
  if (rt->x == NULL) {
    rt->synthetic_x = 0;
    rt->x = &rt->synthetic_x;
    rt->injected_x = true;
    dbg("rotation: injecting synthetic REL_X storage (x=%d)", 0);
  }
  if (rt->y == NULL) {
    rt->synthetic_y = 0;
    rt->y = &rt->synthetic_y;
    rt->injected_y = true;
    dbg("rotation: injecting synthetic REL_Y storage (y=%d)", 0);
  }
}

#endif // !_MOUSE_MOVE_H_
