// soil.h — raw ADC -> soil moisture as % of field capacity (FC).
// Pure (no Arduino), so it is testable on a PC.
//
//   VWC = a * (raw/1000)^-1.5 + b        moisture = VWC / FC * 100, 0..100
//
// a and b come from the calibration workbook and belong to the GPIO pin.
// Raw values assume 12-bit, 11 dB.
#pragma once
#include <math.h>

#define SOIL_FC_VWC   16.8354567f   
#define SOIL_RAW_MIN  100.0f        // below or above this range = sensor fault
#define SOIL_RAW_MAX  4000.0f
#define SOIL_SAMPLES  32            // ADC samples averaged per reading

struct SoilReading { bool ok; float vwc; float moisture; };

inline SoilReading soilConvert(int gpio, float rawMean) {
  SoilReading r = { false, 0.0f, 0.0f };
  float a, b;
  switch (gpio) {
    case 35: a = 13.0163684f; b = 6.8686768f; break;   // lowland, tomato
    case 32: a = 12.8133169f; b = 7.6341425f; break;   // lowland, eggplant
    case 34: a = 14.0344615f; b = 8.0690533f; break;   // highland, bell pepper
    default: return r;                                 // uncalibrated pin
  }
  if (!(rawMean >= SOIL_RAW_MIN && rawMean <= SOIL_RAW_MAX)) return r;   // before the formula
  r.ok  = true;
  r.vwc = a * powf(rawMean / 1000.0f, -1.5f) + b;
  float pct = r.vwc / SOIL_FC_VWC * 100.0f;
  r.moisture = pct > 100.0f ? 100.0f : (pct < 0.0f ? 0.0f : pct);
  return r;
}
