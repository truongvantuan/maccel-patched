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
    rt->x = &value->value;
    break;
  case REL_Y:
    rt->y = &value->value;
    break;
  default:
    dbg("bad movement input_value: (code, value) = (%d, %d)", value->code,
        value->value);
  }
}

static inline int rt_get_x(struct maccel_runtime *rt) {
  if (rt->x == NULL)
    return NONE_EVENT_VALUE;
  return *rt->x;
}

static inline int rt_get_y(struct maccel_runtime *rt) {
  if (rt->y == NULL)
    return NONE_EVENT_VALUE;
  return *rt->y;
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
