// reservoir.h — JSN-SR04T tank level: percent, safe/unsafe lock, dashboard push, low notification.
// One Reservoir per tank (water, fertilizer). The lock is local (no network needed).
#pragma once
#include <Arduino.h>
#include "rtdb_client.h"
#include "firebase_uploader.h"   // firebaseEpochMs()
#include "json_field.h"

// Measured tank distances, sensor face to water (override at compile time if remounted).
// Anything under 20 cm (RES_MIN_CM) is a bad read: the JSN-SR04T cannot measure close to its face.
#ifndef RES_WATER_EMPTY_CM
#define RES_WATER_EMPTY_CM 65.0f
#endif
#ifndef RES_WATER_FULL_CM
#define RES_WATER_FULL_CM   30.0f
#endif
#ifndef RES_FERT_EMPTY_CM
#define RES_FERT_EMPTY_CM  53.0f
#endif
#ifndef RES_FERT_FULL_CM
#define RES_FERT_FULL_CM    23.0f
#endif

// Serial print of every tank read (bench testing). Set to 0 to silence.
#ifndef RES_DEBUG_PRINT
#define RES_DEBUG_PRINT 1
#endif

#define RES_PINGS            3
#define RES_MIN_CM           20.0f    // closer than this = bad read
#define RES_MAX_CM           450.0f   // farther than this = bad read
#define RES_LOW_DEFAULT_PCT  30.0f    // at or below: unsafe (config/reservoir_low)
#define RES_UNLOCK_GAP_PCT   5.0f     // safe again at low + this
#define RES_BAD_READS_MAX    3
#define RES_PING_GAP_MS      25UL
#define RES_ECHO_TIMEOUT_US  30000UL
#define RES_PUSH_INTERVAL_MS 10000UL

// Pure
inline float reservoirPercent(float cm, float emptyCm, float fullCm) {
  float pct = 100.0f * (emptyCm - cm) / (emptyCm - fullCm);
  return constrain(pct, 0.0f, 100.0f);
}

// Each tank's low level, set on the dashboard (5 to 95).
struct ReservoirLow { float water; float fertilizer; };

// Pure — a missing, non-number or out-of-range field keeps the `lastGood` value.
inline ReservoirLow parseReservoirLow(const String& payload, const ReservoirLow& lastGood) {
  ReservoirLow r = lastGood;
  JsonField::readRange(payload, "water",      5.0f, 95.0f, r.water);
  JsonField::readRange(payload, "fertilizer", 5.0f, 95.0f, r.fertilizer);
  return r;
}

inline ReservoirLow fetchReservoirLow(RtdbClient& c, const ReservoirLow& lastGood) {
  String payload;
  if (!c.get("config/reservoir_low", payload)) return lastGood;
  return parseReservoirLow(payload, lastGood);
}

struct Reservoir {
  const char* name;      // "water" | "fertilizer" (path + notification source)
  const char* message;   // notification text
  int   trigPin, echoPin;
  float emptyCm, fullCm;

  const char* why = "";          // why the last read failed (for the Serial print)
  bool  safe = true;             // false = tank locked
  float lowPct = RES_LOW_DEFAULT_PCT;
  bool  lowByLevel = false;      // current low event came from the level
  int   badReads = 0;
  bool  haveGood = false;
  float level = 0;
  unsigned long long goodAtMs = 0;   // epoch ms of the last good read (0 = no clock then)

  bool lockedByReads = false;    // locked by failed reads (not by level); one notification per lock
  bool notifyFault = false;      // the pending notification is for failed reads, not a low level
  bool notifyPending = false; unsigned long long notifyMs = 0;
  bool notifyTried = false;   unsigned long lastNotifyTryMs = 0;
  bool pushedOnce = false;    unsigned long lastPushMs = 0;

  // Simulation (serial commands)
  bool  useSim = false; float simPct = 0;   // LEVEL: feed a level instead of pinging
  bool  forced = false;                     // WATER: safe flag set by hand, sensor ignored

  Reservoir(const char* n, const char* msg, int trig, int echo, float empty, float full)
    : name(n), message(msg), trigPin(trig), echoPin(echo), emptyCm(empty), fullCm(full) {}

  void begin() {
    pinMode(trigPin, OUTPUT);
    pinMode(echoPin, INPUT);
    digitalWrite(trigPin, LOW);
  }

  // One tank read: 3 pings, median of the valid ones. -1 = bad read.
  float measureCm() {
    float v[RES_PINGS]; int n = 0; int noEcho = 0, close_ = 0, far_ = 0;
    for (int i = 0; i < RES_PINGS; i++) {
      if (i > 0) delay(RES_PING_GAP_MS);
      digitalWrite(trigPin, LOW);  delayMicroseconds(2);
      digitalWrite(trigPin, HIGH); delayMicroseconds(10);
      digitalWrite(trigPin, LOW);
      unsigned long us = pulseIn(echoPin, HIGH, RES_ECHO_TIMEOUT_US);
      if (us == 0) { noEcho++; continue; }           // no echo
      float cm = us / 58.0f;
      if (cm < RES_MIN_CM) close_++;
      else if (cm > RES_MAX_CM) far_++;
      else v[n++] = cm;
    }
    if (n == 0) {
      why = (noEcho >= close_ && noEcho >= far_) ? "no echo (check wiring/pins/power)"
          : (close_ >= far_ ? "too close (under 20 cm)" : "too far (over 450 cm)");
      return -1.0f;
    }
    for (int i = 1; i < n; i++) {                    // tiny insertion sort
      float k = v[i]; int j = i - 1;
      while (j >= 0 && v[j] > k) { v[j + 1] = v[j]; j--; }
      v[j + 1] = k;
    }
    return (n % 2) ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2.0f;
  }

  // pct < 0 = failed read. Safe/unsafe state machine.
  void apply(float pct) {
    if (pct < 0) {
      if (badReads < 255) badReads++;
      if (badReads >= RES_BAD_READS_MAX) {                // keep the last good level
        if (safe && !lockedByReads) {                    // new lock from failed reads: one notification
          lockedByReads = true;
          notifyFault = true; notifyPending = true; notifyTried = false; notifyMs = firebaseEpochMs();
        }
        safe = false;
      }
      return;
    }
    badReads = 0;
    lockedByReads = false;
    level = pct; haveGood = true; goodAtMs = firebaseEpochMs();
    if (pct <= lowPct) {
      safe = false;
      if (!lowByLevel) {                                  // new low event: one notification
        lowByLevel = true; notifyFault = false; notifyPending = true; notifyTried = false; notifyMs = firebaseEpochMs();
      }
    } else if (pct >= lowPct + RES_UNLOCK_GAP_PCT) {
      safe = true; lowByLevel = false; notifyPending = false;   // recovered: drop an unsent notification
    }
    // between the two: no change
  }

  void read() {
    if (forced) return;
    float pct, cm = -1.0f;
    if (useSim) pct = simPct;
    else { cm = measureCm(); pct = (cm < 0) ? -1.0f : reservoirPercent(cm, emptyCm, fullCm); }
    apply(pct);
#if RES_DEBUG_PRINT
    if (pct < 0)      Serial.printf("RES %s: BAD READ (%d in a row) %s safe=%s\n", name, badReads, useSim ? "(simulated failure)" : why, safe ? "yes" : "NO");
    else if (useSim)  Serial.printf("RES %s: sim %.1f%% safe=%s\n", name, pct, safe ? "yes" : "NO");
    else              Serial.printf("RES %s: %.1f cm -> %.1f%% safe=%s\n", name, cm, pct, safe ? "yes" : "NO");
#endif
  }

  void force(bool s) { safe = s; forced = true; useSim = false; }
};

inline bool reservoirDue(bool once, unsigned long last) {
  return !once || (millis() - last >= RES_PUSH_INTERVAL_MS);
}

// Dashboard writes. At most ONE HTTP request per call, so a loop() pass stays short.
// No write without a system ID, a clock, or (for the level) a good read.
inline void reservoirService(RtdbClient& c, Reservoir& a, Reservoir& b) {
  if (!c.hasSystemId()) return;
  unsigned long long now = firebaseEpochMs();
  if (now == 0ULL) return;
  Reservoir* t[2] = { &a, &b };

  for (Reservoir* r : t) {                                // low notification (retried until sent)
    if (!r->notifyPending || !reservoirDue(r->notifyTried, r->lastNotifyTryMs)) continue;
    r->notifyTried = true; r->lastNotifyTryMs = millis();
    if (r->notifyMs == 0ULL) r->notifyMs = now;
    char path[64], body[200];
    const char* msg = !r->notifyFault ? r->message
                    : (r->name[0] == 'w' ? "Water reservoir sensor is not reading"
                                         : "Fertilizer reservoir sensor is not reading");
    const char* type = r->notifyFault ? "reservoir_sensor" : "reservoir_low";
    snprintf(path, sizeof(path), "notifications/%s_%s_%llu", type, r->name, r->notifyMs);
    snprintf(body, sizeof(body),
             "{\"type\":\"%s\",\"source\":\"%s\",\"message\":\"%s\",\"createdAt\":%llu}",
             type, r->name, msg, r->notifyMs);
    if (c.put(path, body)) r->notifyPending = false;
    return;
  }

  for (Reservoir* r : t) {                                // level, every 10 s at most
    bool sensorOk = r->badReads < RES_BAD_READS_MAX;
    if ((sensorOk && (!r->haveGood || r->goodAtMs == 0ULL)) || !reservoirDue(r->pushedOnce, r->lastPushMs)) continue;
    r->pushedOnce = true; r->lastPushMs = millis();
    char path[40], body[128], level[24] = "";
    snprintf(path, sizeof(path), "reservoirs/%s", r->name);
    if (!r->haveGood) {
      // No good read since boot: send only the fault, so the level and time
      // already stored from before the restart are kept.
      snprintf(body, sizeof(body), "{\"low\":%s,\"sensorOk\":false}", r->safe ? "false" : "true");
      c.patch(path, body);
      return;
    }
    snprintf(level, sizeof(level), "\"level\":%.1f,", r->level);   // last good level
    snprintf(body, sizeof(body), "{%s\"low\":%s,\"sensorOk\":%s,\"updatedAt\":%llu}",
             level, r->safe ? "false" : "true", sensorOk ? "true" : "false",
             r->goodAtMs ? r->goodAtMs : now);
    c.put(path, body);
    return;
  }
}