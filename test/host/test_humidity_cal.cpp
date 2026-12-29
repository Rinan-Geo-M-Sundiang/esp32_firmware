// From the repo root (run both):
//   g++ -std=gnu++11 -Isrc test/host/test_humidity_cal.cpp -o /tmp/t && /tmp/t
//   g++ -std=gnu++11 -DHUMIDITY_CAL_ENABLED=0 -Isrc test/host/test_humidity_cal.cpp -o /tmp/t && /tmp/t
#include <cmath>
#include <cstdio>
#include "humidity_cal.h"

int main() {
  const float raw[6]     = {0, 40, 70, 84, 99, 100};
  const float want[6][3] = {
    {  0.00f,   0.00f,  0.00f},
    { 37.52f,  38.62f, 38.68f},
    { 68.89f,  70.66f, 69.15f},
    { 83.54f,  85.62f, 83.37f},
    { 99.23f, 100.00f, 98.61f},
    {100.00f, 100.00f, 99.63f}};
  int fails = 0;
  for (int i = 0; i < 3; i++) {
    for (int r = 0; r < 6; r++) {
      float exp = HUMIDITY_CAL_ENABLED ? want[r][i] : raw[r];
      float got = correctHumidity(i, raw[r]);
      if (!(std::fabs(got - exp) <= 0.01f)) {
        printf("FAIL sensor %d raw %.0f: got %.3f, want %.2f\n", i + 1, raw[r], got, exp);
        fails++;
      }
    }
    if (!std::isnan(correctHumidity(i, NAN))) { printf("FAIL sensor %d: nan lost\n", i + 1); fails++; }
  }
  printf(fails ? "%d FAILED\n" : "ALL PASSED\n", fails);
  return fails ? 1 : 0;
}
