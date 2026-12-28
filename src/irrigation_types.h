// irrigation_types.h — data structures for the dual-zone (lowland/highland)
// threshold + VPD-gated irrigation logic. See the finalized irrigation
// design doc ("e-Tanim — ESP32 Irrigation Logic FINALIZED v1.0") for the
// full grill trail (Q1-Q5) behind these values.
#pragma once
#include <Arduino.h>
#include <math.h>    // NAN in soilAverage()
#include "json_field.h"  // JsonField::asFloat, used by parseZoneThresholds below

#ifdef ARDUINO
  #include "rtdb_client.h"  // only fetchZoneThresholds (Arduino-only) needs this
#endif

enum IrrigationCause { NONE, NORMAL, EMERGENCY };

struct ZoneThresholds {
  float smNormal;     // %FC — normal-start ceiling
  float smEmergency;  // %FC — emergency-start ceiling (drier than smNormal)
  float smStop;       // %FC — stop floor
  float vpdGate;       // kPa — per-zone VPD start gate (see VPD_START_GATE note below)
};

struct ZoneReading {
  float moisture;     // %FC, already averaged/fail-closed upstream
  float temperature;  // deg C
  float humidity;     // % RH
  bool  valid;         // DHT22 good (temperature, humidity). Misting needs only this.
  bool  soilValid;     // soil sensor good. Irrigation needs both.
};

// One sensor set (DHT22 + soil probe) as last read.
struct SensorSet { float temp, hum, moisture; bool dhtOk, soilOk; };

// Pure — a zone from its sets. Any faulted set faults that half of the zone;
// the faulted half keeps its previous values.
inline ZoneReading zoneFrom(ZoneReading z, const SensorSet* s, int n) {
  float temp = 0, hum = 0, moist = 0;
  z.valid = true; z.soilValid = true;
  for (int i = 0; i < n; i++) {
    temp += s[i].temp; hum += s[i].hum; moist += s[i].moisture;
    z.valid     = z.valid && s[i].dhtOk;
    z.soilValid = z.soilValid && s[i].soilOk;
  }
  if (z.valid)     { z.temperature = temp / n; z.humidity = hum / n; }
  if (z.soilValid) z.moisture = moist / n;
  return z;
}

// Pure — mean moisture over fully good sets. NAN = none, so nothing is written.
inline float soilAverage(const SensorSet* s, int n) {
  float sum = 0; int count = 0;
  for (int i = 0; i < n; i++)
    if (s[i].dhtOk && s[i].soilOk) { sum += s[i].moisture; count++; }
  return count ? sum / count : NAN;
}

struct ZoneState {
  bool autoActive     = false;
  bool manualOverride = false;
  bool finalActive    = false;
  bool sensorFault    = false;
};

// Old mechanical lock (2nd capped Emergency pulse in 6 h); the failure check replaces it.
struct EmergencyCapHistory {
  unsigned long escalationWindowStartMs = 0;  // 0 = no event pending in the 6-hr window
  bool          mechanicalLock          = false; // true = locked, dashboard-clear required
};

// Rest after an auto irrigation pulse (core 2). RAM only: a reboot ends it.
struct ZoneRest {
  unsigned long   startMs = 0;
  unsigned long   ms      = 0;     // 0 = not resting
  IrrigationCause after   = NONE;  // cause of the pulse that started it
};

// RETIRED — evaluateZone() no longer reads this; each zone now carries its
// own vpdGate field in ZoneThresholds instead of sharing one global value.
// Kept only as the starting value for both zones below so 0.6f isn't typed
// twice; do not add new reads of this macro.
#define VPD_START_GATE 0.6f  // kPa — former shared gate, both crops

// ── TESTING_FAST_TIMERS: shrinks the rests and the lock window to seconds for
// simulator testing. Do not define it on real hardware. ──────────────────────
#ifdef TESTING_FAST_TIMERS
  #define REST_EMERGENCY_MS                 (20UL * 1000UL)
  #define REST_NORMAL_MS                    (15UL * 1000UL)
  #define CAPPED_EMERGENCY_REPEAT_WINDOW_MS (2UL * 60UL * 1000UL)
#else
  #define REST_EMERGENCY_MS                 (30UL * 60UL * 1000UL)
  #define REST_NORMAL_MS                    (10UL * 60UL * 1000UL)
  #define CAPPED_EMERGENCY_REPEAT_WINDOW_MS (6UL * 60UL * 60UL * 1000UL)
#endif

// ── Finalized per-crop thresholds (lowland = tomato + eggplant, shared
// compartment; highland = bell pepper, separate compartment) ───────────────
static ZoneThresholds lowlandThresh  = { 70.0f, 60.0f, 80.0f, VPD_START_GATE };
static ZoneThresholds highlandThresh = { 75.0f, 70.0f, 80.0f, VPD_START_GATE };

// ─── Dual-zone thresholds read live from RTDB ──────────────────────────────
// Moved here (out of config_types.h) because this is where ZoneThresholds
// itself is defined — config_types.h is included before this file in
// main.ino, so referencing ZoneThresholds there fails to compile ("does
// not name a type"). Putting the parsing code next to the type it parses
// into avoids relying on include order at all.

// Pure — reads a flat JSON payload. Missing fields come from `lastGood`. If any
// field is not a number in range, or the levels are out of order
// (smEmergency <= smNormal < smStop), the whole set is ignored.
inline ZoneThresholds parseZoneThresholds(const String& payload,
                                           const ZoneThresholds& lastGood) {
  ZoneThresholds r = lastGood;
  bool ok = JsonField::readRange(payload, "smNormal",    20.0f, 90.0f, r.smNormal)
         && JsonField::readRange(payload, "smEmergency", 20.0f, 90.0f, r.smEmergency)
         && JsonField::readRange(payload, "smStop",      20.0f, 90.0f, r.smStop)
         && JsonField::readRange(payload, "vpdGate",      0.1f,  3.0f, r.vpdGate);
  return ok && r.smEmergency <= r.smNormal && r.smNormal < r.smStop ? r : lastGood;
}

#ifdef ARDUINO
inline ZoneThresholds fetchZoneThresholds(RtdbClient& client, const char* path,
                                           const ZoneThresholds& defaults) {
  String payload;
  if (!client.get(path, payload)) return defaults;
  Serial.printf("ZONE_THRESH_RAW %s: %s\n", path, payload.c_str());
  return parseZoneThresholds(payload, defaults);
}
#endif