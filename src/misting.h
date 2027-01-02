// misting.h — highland misting logic.
//
// Rule (decision log item 3): misting starts when temperature >= tempOn
// OR relative humidity <= humidityOn, AND the water reservoir is safe.
// Low water stops misting, because the misting pump draws from the water
// reservoir (decision log item 4). Misting does not use VPD.
//
// Reuses: JsonField (parsing), ZoneReading (sensor input), Pump
// (relay + override handling), PolledConfig (called from main.ino).
// The decision is pure and has no Arduino dependency, so it is
// testable on a PC.
#pragma once
#include "json_field.h"
#include "irrigation_types.h"   // ZoneReading
#include "pump.h"

#ifdef ARDUINO
  #include "rtdb_client.h"
#endif

struct MistConfig {
  float tempOn;      // deg C — start at or above this
  float humidityOn;  // % RH  — start at or below this
};

// Defaults used until config/misting is read.
static const MistConfig MIST_DEFAULTS = { 32.0f, 70.0f };

#define MIST_RUN_MS  MAX_RUN_MS               // one auto run (core 2: 30 s)
#ifdef TESTING_FAST_TIMERS
  #define MIST_REST_MS (10UL * 1000UL)
#else
  #define MIST_REST_MS (5UL * 60UL * 1000UL)   // rest after every auto run
#endif

// Pure — a missing, non-number or out-of-range field keeps the `lastGood` value.
inline MistConfig parseMistConfig(const String& payload, const MistConfig& lastGood) {
  MistConfig r = lastGood;
  JsonField::readRange(payload, "tempOn",     30.0f, 40.0f, r.tempOn);
  JsonField::readRange(payload, "humidityOn", 30.0f, 75.0f, r.humidityOn);
  return r;
}

#ifdef ARDUINO
inline MistConfig fetchMistConfig(RtdbClient& client, const char* path,
                                  const MistConfig& defaults) {
  String payload;
  if (!client.get(path, payload)) return defaults;
  Serial.printf("MIST_CFG_RAW %s: %s\n", path, payload.c_str());
  return parseMistConfig(payload, defaults);
}
#endif

class MistingController {
public:
  explicit MistingController(const MistConfig& cfg = MIST_DEFAULTS) : _cfg(cfg) {}

  void setConfig(const MistConfig& cfg) { _cfg = cfg; }
  const MistConfig& config() const { return _cfg; }

  // What auto mode wants right now. Fails closed on a bad sensor or
  // an unsafe water reservoir.
  bool decide(const ZoneReading& r, bool waterSafe) const {
    if (!waterSafe || !r.valid) return false;
    return r.temperature >= _cfg.tempOn || r.humidity <= _cfg.humidityOn;
  }

  // Decide, then drive the pump. Low water also cancels a manual
  // override (same rule as fertilizer lock). A sensor fault blocks
  // auto only; manual override still works. An auto run lasts up to
  // MIST_RUN_MS and is followed by a rest, however it ended. Manual runs
  // ignore the rest and do not start one.
  void update(Pump& pump, const ZoneReading& r, bool waterSafe, bool locked = false) {
    if (!waterSafe || locked) pump.overrideActive = false;
    unsigned long now  = millis();
    bool          want = !locked && decide(r, waterSafe);
    if (_resting && now - _sinceMs >= MIST_REST_MS) _resting = false;
    if (_running && (!want || now - _sinceMs >= MIST_RUN_MS)) {
      _running = false;
      _resting = true;
      _sinceMs = now;
    } else if (!_running && !_resting && want && !pump.overrideActive) {
      _running = true;
      _sinceMs = now;
    }
    pump.update(_running);
  }

  bool autoRunning() const { return _running; }
  bool restOver()    const { return !_resting; }

private:
  MistConfig    _cfg;
  bool          _running = false;   // an auto run is on
  bool          _resting = false;
  unsigned long _sinceMs = 0;       // start of the current run or rest
};