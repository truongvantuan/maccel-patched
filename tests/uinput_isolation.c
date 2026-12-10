/*
 * End to end check for the maccel per-device state patch.
 *
 * Creates two uinput mice, drives mouse A at a fixed cadence while mouse B
 * emits reports in between, and reads back what the compositor would see on
 * A's event node (maccel rewrites the events before evdev queues them).
 *
 * If the driver keeps one timestamp per module instead of per device, A
 * measures its speed against B's last report: same hand movement, much
 * higher reported speed, much more acceleration. That is the bug this test
 * detects. Run it once with the stock module and once with the patched one.
 *
 * Build:
 *   gcc -O2 -o uinput_isolation tests/uinput_isolation.c
 * Run (needs root for /dev/input/event*):
 *   ./uinput_isolation solo | interleaved | buttons
 */

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define FRAMES 20
#define A_DELTA 40
#define B_DELTA 40
#define A_PERIOD_NS 10000000LL /* 10 ms -> 4 counts/ms at 1600 DPI */
#define B_PERIOD_NS 1000000LL  /* 1 ms, interleaved between A frames */

struct mouse {
  int ufd;
  int efd;
  char name[64];
};

static long long now_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (long long)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static void sleep_until(long long deadline_ns) {
  struct timespec ts = {(time_t)(deadline_ns / 1000000000LL),
                        (long)(deadline_ns % 1000000000LL)};
  while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {
  }
}

static int find_event_node(const char *name, char *out, size_t out_len) {
  /* Wait for udev to publish the node, then look it up by device name. */
  for (int attempt = 0; attempt < 100; attempt++) {
    for (int i = 0; i < 64; i++) {
      char path[128];
      char name_path[160];
      snprintf(path, sizeof path, "/sys/class/input/event%d/device/name", i);
      int fd = open(path, O_RDONLY);
      if (fd < 0)
        continue;
      char buf[128] = {0};
      ssize_t n = read(fd, buf, sizeof buf - 1);
      close(fd);
      if (n <= 0)
        continue;
      buf[strcspn(buf, "\n")] = '\0';
      if (strcmp(buf, name) != 0)
        continue;
      snprintf(name_path, sizeof name_path, "/dev/input/event%d", i);
      if (access(name_path, R_OK) != 0)
        continue;
      snprintf(out, out_len, "%s", name_path);
      return 0;
    }
    usleep(20000);
  }
  return -1;
}

static int create_mouse(struct mouse *mouse, char tag) {
  mouse->ufd = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
  if (mouse->ufd < 0) {
    perror("open /dev/uinput");
    return -1;
  }

  if (ioctl(mouse->ufd, UI_SET_EVBIT, EV_KEY) < 0 ||
      ioctl(mouse->ufd, UI_SET_KEYBIT, BTN_LEFT) < 0 ||
      ioctl(mouse->ufd, UI_SET_EVBIT, EV_REL) < 0 ||
      ioctl(mouse->ufd, UI_SET_RELBIT, REL_X) < 0 ||
      ioctl(mouse->ufd, UI_SET_RELBIT, REL_Y) < 0) {
    perror("uinput capability");
    return -1;
  }

  struct uinput_setup setup;
  memset(&setup, 0, sizeof setup);
  setup.id.bustype = BUS_USB;
  setup.id.vendor = 0x1d6b;
  setup.id.product = 0x0104;
  snprintf(setup.name, sizeof setup.name, "maccel-test-%c", tag);

  if (ioctl(mouse->ufd, UI_DEV_SETUP, &setup) < 0 ||
      ioctl(mouse->ufd, UI_DEV_CREATE) < 0) {
    perror("uinput create");
    return -1;
  }

  snprintf(mouse->name, sizeof mouse->name, "%s", setup.name);

  char node[64];
  if (find_event_node(setup.name, node, sizeof node) < 0) {
    fprintf(stderr, "event node for %s not found\n", setup.name);
    return -1;
  }

  mouse->efd = open(node, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  if (mouse->efd < 0) {
    perror("open event node");
    return -1;
  }
  return 0;
}

static void destroy_mouse(struct mouse *mouse) {
  if (mouse->efd >= 0)
    close(mouse->efd);
  if (mouse->ufd >= 0) {
    ioctl(mouse->ufd, UI_DEV_DESTROY);
    close(mouse->ufd);
  }
}

static void emit_motion(struct mouse *mouse, int dx, int dy) {
  struct input_event events[3];
  memset(events, 0, sizeof events);
  events[0].type = EV_REL;
  events[0].code = REL_X;
  events[0].value = dx;
  events[1].type = EV_REL;
  events[1].code = REL_Y;
  events[1].value = dy;
  events[2].type = EV_SYN;
  events[2].code = SYN_REPORT;
  const ssize_t written = write(mouse->ufd, events, sizeof events);
  (void)written;
}

static void emit_button(struct mouse *mouse, int down) {
  struct input_event events[2];
  memset(events, 0, sizeof events);
  events[0].type = EV_KEY;
  events[0].code = BTN_LEFT;
  events[0].value = down;
  events[1].type = EV_SYN;
  events[1].code = SYN_REPORT;
  const ssize_t written = write(mouse->ufd, events, sizeof events);
  (void)written;
}

/* Drain the event node and return the last REL_X of the batch. */
static int read_back_dx(struct mouse *mouse) {
  struct input_event events[64];
  int last_x = 0;
  int saw = 0;
  for (;;) {
    ssize_t n = read(mouse->efd, events, sizeof events);
    if (n <= 0)
      break;
    size_t count = (size_t)n / sizeof events[0];
    for (size_t i = 0; i < count; i++) {
      if (events[i].type == EV_REL && events[i].code == REL_X) {
        last_x = events[i].value;
        saw = 1;
      }
    }
  }
  return saw ? last_x : 0;
}

int main(int argc, char **argv) {
  const char *mode = argc > 1 ? argv[1] : "solo";

  struct mouse a = {.ufd = -1, .efd = -1};
  struct mouse b = {.ufd = -1, .efd = -1};

  if (create_mouse(&a, 'A') < 0)
    return 1;

  const int interleaved = strcmp(mode, "interleaved") == 0;
  if (interleaved && create_mouse(&b, 'B') < 0)
    return 1;

  if (strcmp(mode, "stress") == 0) {
    /* Back-to-back reports: dt is microseconds, speeds saturate, and the
     * clamps must keep the output bounded. The stock driver's unguarded
     * divisions are the reason this runs at all. */
    int worst = 0;
    for (int i = 0; i < 200000; i++) {
      int dx = (i % 2) ? 4096 : -4096;
      emit_motion(&a, dx, dx / 2);
      if (i % 512 == 0) {
        int back = read_back_dx(&a);
        if (back > worst)
          worst = back;
        if (back < -worst)
          worst = -back;
      }
    }
    usleep(50000);
    int back = read_back_dx(&a);
    if (back > worst)
      worst = back;
    printf("stress: 200000 reports, largest output %d counts (bound %d) -> %s\n",
           worst, 4096 * 64, (worst <= 4096 * 64) ? "PASS" : "FAIL");
    destroy_mouse(&a);
    return (worst <= 4096 * 64) ? 0 : 2;
  }

  if (strcmp(mode, "buttons") == 0) {
    emit_button(&a, 1);
    emit_button(&a, 0);
    struct input_event events[64];
    int presses = 0, releases = 0;
    usleep(50000);
    for (;;) {
      ssize_t n = read(a.efd, events, sizeof events);
      if (n <= 0)
        break;
      size_t count = (size_t)n / sizeof events[0];
      for (size_t i = 0; i < count; i++) {
        if (events[i].type == EV_KEY && events[i].code == BTN_LEFT) {
          if (events[i].value)
            presses++;
          else
            releases++;
        }
      }
    }
    printf("button press events: %d, release events: %d -> %s\n", presses,
           releases,
           (presses == 1 && releases == 1) ? "PASS" : "FAIL");
    destroy_mouse(&a);
    return (presses == 1 && releases == 1) ? 0 : 2;
  }

  /* Warm up: the first report after connect is deliberately passed through. */
  emit_motion(&a, A_DELTA, 0);
  usleep(20000);
  read_back_dx(&a);
  if (interleaved) {
    emit_motion(&b, B_DELTA, 0);
    usleep(20000);
    read_back_dx(&b);
  }

  long long total = 0;
  int min = 1 << 30;
  int max = -(1 << 30);
  int values[FRAMES];

  long long next = now_ns() + A_PERIOD_NS;
  for (int frame = 0; frame < FRAMES; frame++) {
    /* B reports every 1 ms until A is due again. */
    if (interleaved) {
      long long b_next = now_ns() + B_PERIOD_NS;
      while (b_next < next) {
        sleep_until(b_next);
        emit_motion(&b, B_DELTA, 0);
        read_back_dx(&b);
        b_next += B_PERIOD_NS;
      }
    }

    sleep_until(next);
    emit_motion(&a, A_DELTA, 0);
    int dx = read_back_dx(&a);
    values[frame] = dx;
    total += dx;
    if (dx < min)
      min = dx;
    if (dx > max)
      max = dx;
    next += A_PERIOD_NS;
  }

  printf("mode=%s frames=%d requested_dx=%d\n", mode, FRAMES, A_DELTA);
  printf("accelerated dx:");
  for (int i = 0; i < FRAMES; i++)
    printf(" %d", values[i]);
  printf("\nmean=%.2f min=%d max=%d ratio=%.3f\n", (double)total / FRAMES, min,
         max, (double)total / FRAMES / A_DELTA);

  destroy_mouse(&a);
  if (interleaved)
    destroy_mouse(&b);
  return 0;
}
