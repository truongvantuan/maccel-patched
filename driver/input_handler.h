#include "./accel_k.h"
#include "linux/input.h"
#include "mouse_move.h"
#include <linux/hid.h>
#include <linux/slab.h>
#include <linux/version.h>

#if (LINUX_VERSION_CODE < KERNEL_VERSION(6, 11, 0))
#define __cleanup_events 0
#else
#define __cleanup_events 1
#endif

static inline bool rotation_is_enabled(void) {
  return READ_ONCE(maccel_ANGLE_ROTATION) != 0;
}

/*
 * Collect the events EV_REL REL_X and EV_REL REL_Y, once we have both then
 * we accelerate the (x, y) vector and set the EV_REL event's value
 * through the `value_ptr` of each collected event.
 */
static void event(struct input_handle *handle, struct input_value *value_ptr) {
  struct maccel_runtime *rt = handle->private;

  switch (value_ptr->type) {
  case EV_REL: {
    dbg("EV_REL => code %d, value %d", value_ptr->code, value_ptr->value);
    rt_update_mouse_move(rt, value_ptr);
    return;
  }
  case EV_SYN: {
    /*
     * SYN_DROPPED means the input core threw away events we never saw. Any
     * axis pointer we hold from the current frame may already be gone, and
     * the time since the last report no longer matches the movement.
     */
    if (value_ptr->code == SYN_DROPPED) {
      maccel_runtime_reset(rt);
      return;
    }
    if (value_ptr->code != SYN_REPORT)
      return;

    /*
     * A frame can carry several REL_X/REL_Y events; rt_get_x/y return the
     * clamped sum accumulated by rt_update_mouse_move(). Accelerate once.
     */
    if (rt->sum_x || rt->sum_y) {
      int x = rt_get_x(rt);
      int y = rt_get_y(rt);
      dbg("EV_SYN => code %d", value_ptr->code);

      /*
       * When rotation is active and one axis is missing from this frame,
       * point the missing axis to synthetic storage so f_accelerate can
       * write the rotated cross-axis component into it. The synthetic
       * value is later injected into the event stream by maccel_events().
       *
       * Only on >= 6.11.0: injection into the event buffer is not
       * possible on older kernels, so there is no point in computing
       * the cross-axis component.
       */
#if __cleanup_events
      if (rotation_is_enabled()) {
        rt_ensure_axes_for_rotation(rt);
      }
#endif

      accelerate_ctx(&x, &y, rt);
      dbg("accelerated -> (%d, %d)", x, y);
      rt_set_x(rt, x);
      rt_set_y(rt, y);
    }

    /*
     * Always clear the frame, even when both axes were zero.
     *
     * Upstream only clears it after a non-zero frame, so a report carrying
     * REL_X=0 or REL_Y=0 leaves the other pointer aimed at the previous
     * report's stack buffer; the next single-axis report then writes the
     * accelerated value through that dangling pointer.
     */
    maccel_runtime_reset_frame(rt);
    return;
  }
  default:
    return;
  }
}

#if __cleanup_events
/*
 * Inject synthetic EV_REL events for axes that rotation produced but that
 * were missing from the original frame. Inserted before SYN_REPORT so
 * downstream handlers see a valid event sequence.
 *
 * Gated to >= 6.11.0 only: on older kernels the handler returns void and
 * cannot communicate a new event count to the input subsystem. Writing extra
 * events into the buffer on those kernels is undefined behavior, so the whole
 * path is compiled out there.
 *
 * Out of line and cold: rotation is off by default, so this should not sit in
 * the instruction stream of the hot report path (upstream PR #127).
 */
static noinline __cold unsigned int
inject_rotation_events(struct input_handle *handle, struct maccel_runtime *rt,
                       struct input_value *vals, struct input_value *end) {
  struct input_value *v;
  struct input_value *syn_pos = NULL;
  unsigned int count = end - vals;
  unsigned int max = handle->dev->max_vals;

  /* Find the last SYN_REPORT so we can insert before it */
  for (v = vals; v != end; v++) {
    if (v->type == EV_SYN && v->code == SYN_REPORT)
      syn_pos = v;
  }

  if (rt->injected_x && rt->synthetic_x != NONE_EVENT_VALUE && count < max) {
    if (syn_pos) {
      /* Shift SYN_REPORT and everything after it forward by one */
      memmove(syn_pos + 1, syn_pos, (end - syn_pos) * sizeof(*syn_pos));
      syn_pos->type = EV_REL;
      syn_pos->code = REL_X;
      syn_pos->value = rt->synthetic_x;
      syn_pos++;
      end++;
      count++;
    }
    dbg("rotation: injected synthetic REL_X = %d", rt->synthetic_x);
  }

  if (rt->injected_y && rt->synthetic_y != NONE_EVENT_VALUE && count < max) {
    if (syn_pos) {
      /* Shift SYN_REPORT and everything after it forward by one */
      memmove(syn_pos + 1, syn_pos, (end - syn_pos) * sizeof(*syn_pos));
      syn_pos->type = EV_REL;
      syn_pos->code = REL_Y;
      syn_pos->value = rt->synthetic_y;
      end++;
      count++;
    }
    dbg("rotation: injected synthetic REL_Y = %d", rt->synthetic_y);
  }

  return count;
}
#endif

#if __cleanup_events
static unsigned int maccel_events(struct input_handle *handle,
                                  struct input_value *vals,
                                  unsigned int count) {
#else
static void maccel_events(struct input_handle *handle,
                          const struct input_value *vals, unsigned int count) {
#endif
  struct input_value *v;
  for (v = vals; v != vals + count; v++) {
    event(handle, v);
  }

  struct input_value *end = vals;

  for (v = vals; v != vals + count; v++) {
    if (v->type == EV_REL && v->value == NONE_EVENT_VALUE)
      continue;
    if (end != v) {
      *end = *v;
    }
    end++;
  }

  int _count = end - vals;

#if __cleanup_events
  {
    struct maccel_runtime *rt = handle->private;
    if (rt->injected_x || rt->injected_y)
      _count = inject_rotation_events(handle, rt, vals, end);
  }
#endif

  handle->dev->num_vals = _count;
#if __cleanup_events
  return _count;
#endif
}

/* Same as Linux's input_register_handle but we always add the handle to the
 * head of handlers */
static int input_register_handle_head(struct input_handle *handle) {
  struct input_handler *handler = handle->handler;
  struct input_dev *dev = handle->dev;

#if (LINUX_VERSION_CODE >= KERNEL_VERSION(6, 11, 7))
  /* In 6.11.7 an additional handler pointer was added:
   * https://github.com/torvalds/linux/commit/071b24b54d2d05fbf39ddbb27dee08abd1d713f3
   */
  if (handler->events)
    handle->handle_events = handler->events;
#endif

  int error = mutex_lock_interruptible(&dev->mutex);
  if (error)
    return error;

  list_add_rcu(&handle->d_node, &dev->h_list);
  mutex_unlock(&dev->mutex);
  list_add_tail_rcu(&handle->h_node, &handler->h_list);
  if (handler->start)
    handler->start(handle);
  return 0;
}

static int maccel_connect(struct input_handler *handler, struct input_dev *dev,
                          const struct input_device_id *id) {
  struct input_handle *handle;
  struct maccel_runtime *runtime;
  int error;

  runtime = kzalloc(sizeof(*runtime), GFP_KERNEL);
  if (!runtime)
    return -ENOMEM;

  handle = kzalloc(sizeof(*handle), GFP_KERNEL);
  if (!handle) {
    kfree(runtime);
    return -ENOMEM;
  }

  maccel_runtime_init(runtime);

  handle->dev = input_get_device(dev);
  handle->handler = handler;
  handle->name = "maccel";
  handle->private = runtime;

  error = input_register_handle_head(handle);
  if (error)
    goto err_free_runtime;

  error = input_open_device(handle);
  if (error)
    goto err_unregister_handle;

  printk(KERN_INFO pr_fmt("maccel flags: DEBUG=%s; FIXEDPT_BITS=%d"),
         DEBUG_TEST ? "true" : "false", FIXEDPT_BITS);

  printk(KERN_INFO pr_fmt("maccel connecting to device: %s (%s at %s)"),
         dev_name(&dev->dev), dev->name ?: "unknown", dev->phys ?: "unknown");

  return 0;

err_unregister_handle:
  input_unregister_handle(handle);

err_free_runtime:
  kfree(handle->private);
  input_put_device(handle->dev);
  kfree(handle);
  return error;
}

static void maccel_disconnect(struct input_handle *handle) {
  void *runtime = handle->private;

  input_close_device(handle);
  input_unregister_handle(handle);
  kfree(runtime);
  input_put_device(handle->dev);
  kfree(handle);
}

/*
 * Relative pointer devices only.
 *
 * Upstream matches every device with EV_REL, which includes wheel-only nodes,
 * relative gamepads and rotary encoders. Requiring BTN_LEFT means the handler
 * only ever attaches to something that can actually move a pointer, so no
 * unrelated device gets put behind the curve.
 */
static const struct input_device_id my_ids[] = {
    {.flags = INPUT_DEVICE_ID_MATCH_EVBIT | INPUT_DEVICE_ID_MATCH_KEYBIT,
     .evbit = {BIT_MASK(EV_REL)},
     .keybit = {[BIT_WORD(BTN_LEFT)] = BIT_MASK(BTN_LEFT)}},
    {},
};

MODULE_DEVICE_TABLE(input, my_ids);

struct input_handler maccel_handler = {.events = maccel_events,
                                       .connect = maccel_connect,
                                       .disconnect = maccel_disconnect,
                                       .name = "maccel",
                                       .id_table = my_ids};
