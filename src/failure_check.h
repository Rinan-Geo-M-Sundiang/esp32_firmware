// failure_check.h — did watering / misting have an effect? (core 2, "Failure check")
// Feed sample() after every sensor read and update() every loop. Pure except load()/save().
#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include "irrigation_types.h"

// Thresholds need a field test.
#define CHECK_EMERGENCY_MIN_RISE  1.0f   // %: less than this = failure
#define CHECK_NORMAL_MIN_RISE     0.5f   // %: this or less = failure
#define CHECK_MIST_HUM_RISE       1.0f   // % RH
#define CHECK_MIST_TEMP_FALL      0.5f   // deg C
#define CHECK_EMERGENCY_LIMIT     3
#define CHECK_NORMAL_LIMIT        5
#define CHECK_MIST_LIMIT          5
#define CHECK_SAMPLES             12     // 1 minute of 5 s readings

struct MinuteAvg {
  float v[CHECK_SAMPLES]; int n = 0, i = 0;
  void push(float x) { v[i] = x; i = (i + 1) % CHECK_SAMPLES; if (n < CHECK_SAMPLES) n++; }
  void reset() { n = 0; i = 0; }
  bool full() const { return n == CHECK_SAMPLES; }
  float avg() const { float s = 0; for (int k = 0; k < n; k++) s += v[k]; return n ? s / n : 0; }
};

// Lock state kept in flash; only Clear fault resets it.
struct FaultState {
  bool locked = false;
  int  failA = 0, failB = 0;   // irrigation: Emergency, Normal. Misting: failA only.
  unsigned long since = 0;     // epoch seconds, 0 = clock unknown
  bool dirty = true;           // status/faults still has to be written

  void load(const char* k) {
    Preferences p; char key[16];
    if (!p.begin("faults", true)) return;
    snprintf(key, sizeof(key), "%s_l", k); locked = p.getInt(key, 0) != 0;
    snprintf(key, sizeof(key), "%s_a", k); failA  = p.getInt(key, 0);
    snprintf(key, sizeof(key), "%s_b", k); failB  = p.getInt(key, 0);
    snprintf(key, sizeof(key), "%s_s", k); since  = (unsigned long)p.getInt(key, 0);
    p.end();
  }
  void save(const char* k) {
    Preferences p; char key[16];
    dirty = true;
    if (!p.begin("faults", false)) return;
    snprintf(key, sizeof(key), "%s_l", k); p.putInt(key, locked);
    snprintf(key, sizeof(key), "%s_a", k); p.putInt(key, failA);
    snprintf(key, sizeof(key), "%s_b", k); p.putInt(key, failB);
    snprintf(key, sizeof(key), "%s_s", k); p.putInt(key, (int)since);
    p.end();
  }
  // status/faults/<zone> body
  void json(char* out, size_t size) const {
    int n = failA > failB ? failA : failB;
    snprintf(out, size, "{\"locked\":%s,\"failures\":%d,\"since\":%lu}",
             locked ? "true" : "false", n, since);
  }
};

struct ZoneCheck {
  FaultState f;
  MinuteAvg  w;
  IrrigationCause cause = NONE;   // pulse being judged, NONE = nothing pending
  bool  running = false, hasBefore = false;
  int   restN = 0;
  float before = 0, best = 0;

  void sample(float moisture, bool sensorsOk) {
    if (!sensorsOk) { w.reset(); return; }
    w.push(moisture);
    if (cause != NONE && !running && ++restN >= CHECK_SAMPLES && w.avg() > best) best = w.avg();
  }

  void cancel() { cause = NONE; running = false; }
  void clear()  { cancel(); f.locked = false; f.failA = f.failB = 0; f.since = 0; }

  bool pass() { bool c = f.failA || f.failB; f.failA = f.failB = 0; return c; }

  // Judge a finished pulse from its rest. Needs a full minute on both sides.
  bool judge(unsigned long nowS) {
    IrrigationCause c = cause;
    cancel();
    if (!hasBefore || restN < CHECK_SAMPLES) return false;
    float rise = best - before;
    bool failed = c == EMERGENCY ? rise < CHECK_EMERGENCY_MIN_RISE : rise <= CHECK_NORMAL_MIN_RISE;
    if (!failed) return pass();
    if (c == EMERGENCY) f.failA++; else f.failB++;
    if (f.failA >= CHECK_EMERGENCY_LIMIT || f.failB >= CHECK_NORMAL_LIMIT) { f.locked = true; f.since = nowS; }
    return true;
  }

  // `now` = the auto pulse's cause after evaluateZone(). Returns true when f must be saved.
  bool update(IrrigationCause now, float moisture, float smStop, bool sensorsOk,
              bool waterOk, bool manual, bool restOver, unsigned long nowS) {
    if (f.locked) { cancel(); return false; }
    if (!sensorsOk || manual) { cancel(); return false; }
    bool changed = false;
    if (running) {
      if (now != NONE) { cause = now; return false; }   // Normal may turn into Emergency
      running = false;
      if (!waterOk) cancel();                           // cut by the tank lock
      else if (moisture >= smStop) { cancel(); changed = pass(); }
      else { restN = 0; best = -1.0f; }
    } else if (cause != NONE && (restOver || now != NONE)) {
      changed = judge(nowS);                            // rest over, or a new pulse started
    }
    if (!f.locked && now != NONE && !running) {
      cause = now; running = true; hasBefore = w.full(); before = w.avg();
    }
    return changed;
  }
};

struct MistCheck {
  FaultState f;
  MinuteAvg  hum, cool;           // cool = -temperature, so both must rise
  bool  pending = false, running = false, byHum = false, byTemp = false, hasBefore = false;
  int   restN = 0;
  float hum0 = 0, cool0 = 0, humBest = 0, coolBest = 0;

  void sample(float h, float t, bool ok) {
    if (!ok) { hum.reset(); cool.reset(); return; }
    hum.push(h); cool.push(-t);
    if (pending && !running && ++restN >= CHECK_SAMPLES) {
      if (hum.avg()  > humBest)  humBest  = hum.avg();
      if (cool.avg() > coolBest) coolBest = cool.avg();
    }
  }

  void cancel() { pending = running = false; }
  void clear()  { cancel(); f.locked = false; f.failA = 0; f.since = 0; }

  // `autoOn` = an auto run is on; `restOver` = the misting rest has ended.
  bool update(bool autoOn, bool humTrig, bool tempTrig, bool sensorOk, bool waterOk,
              bool manual, bool restOver, unsigned long nowS) {
    if (f.locked || !sensorOk || manual) { cancel(); return false; }
    if (running) {
      if (autoOn) return false;
      running = false;
      if (!waterOk) cancel();
      else { restN = 0; humBest = -1000.0f; coolBest = -1000.0f; }
      return false;
    }
    bool changed = false;
    if (pending && (restOver || autoOn)) {
      pending = false;
      if (hasBefore && restN >= CHECK_SAMPLES) {
        bool ok = (byHum  && humBest  - hum0  >= CHECK_MIST_HUM_RISE) ||
                  (byTemp && coolBest - cool0 >= CHECK_MIST_TEMP_FALL);
        if (ok) { changed = f.failA != 0; f.failA = 0; }
        else {
          changed = true;
          if (++f.failA >= CHECK_MIST_LIMIT) { f.locked = true; f.since = nowS; }
        }
      }
    }
    if (!f.locked && autoOn) {
      pending = running = true; byHum = humTrig; byTemp = tempTrig;
      hasBefore = hum.full(); hum0 = hum.avg(); cool0 = cool.avg();
    }
    return changed;
  }
};