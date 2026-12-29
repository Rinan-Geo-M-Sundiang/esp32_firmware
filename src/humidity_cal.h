// humidity_cal.h — DHT22 humidity correction: true_rh = a * raw_rh + b.
// Fit of 5 points, 28 Dec 2026. Provisional: not an independent accuracy test.
// Pure (no Arduino), so it can be tested on a PC.
#pragma once

#ifndef HUMIDITY_CAL_ENABLED
#define HUMIDITY_CAL_ENABLED 1   // 0 = use raw humidity
#endif

// i = sensor index 0..2 (GPIO 16, 17, 19).
inline float correctHumidity(int i, float raw) {
#if HUMIDITY_CAL_ENABLED
  static const float A[3] = { 1.0459f,  1.0681f,  1.0159f };
  static const float B[3] = { -4.319f,  -4.105f,  -1.961f };
  float rh = A[i] * raw + B[i];
  if (rh < 0.0f)   return 0.0f;
  if (rh > 100.0f) return 100.0f;
  return rh;                     // nan fails both tests, so it stays nan
#else
  (void)i;
  return raw;
#endif
}
