#ifndef __ACCEL_MODE_H
#define __ACCEL_MODE_H

enum accel_mode : unsigned char {
  linear,
  natural,
  synchronous,
  no_accel,
  synchronous_gain,
  lut,
  hv_lut
};

#endif // !__ACCEL_MODE_H
