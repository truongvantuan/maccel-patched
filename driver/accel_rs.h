#include "accel.h"

extern inline struct vector sensitivity_rs(fpt input_speed,
                                           struct accel_args args) {
  return sensitivity(input_speed, args);
}

/*
 * Populate the userspace CLI/TUI copy of the LUT tables from the kernel
 * sysfs parameters so the sensitivity graph shows the live curve instead of
 * the empty-table identity.
 */
void maccel_rs_set_lut_tables(const fpt *hx, const fpt *hy, unsigned int hcount,
                              const fpt *vx, const fpt *vy,
                              unsigned int vcount) {
  unsigned int n;
  unsigned int i;

  n = hcount < LUT_MAX_POINTS ? hcount : LUT_MAX_POINTS;
  for (i = 0; i < n; i++) {
    LUT_TABLE_X[i] = hx[i];
    LUT_TABLE_Y[i] = hy[i];
  }
  LUT_COUNT_X = n;
  LUT_COUNT_Y = n;

  n = vcount < LUT_MAX_POINTS ? vcount : LUT_MAX_POINTS;
  for (i = 0; i < n; i++) {
    LUT_VX_TABLE[i] = vx[i];
    LUT_VY_TABLE[i] = vy[i];
  }
  LUT_VX_COUNT = n;
  LUT_VY_COUNT = n;
}
