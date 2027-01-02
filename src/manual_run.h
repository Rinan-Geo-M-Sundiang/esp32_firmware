// manual_run.h — manual runs from the dashboard (core 2, "Manual run contract").
//
// The dashboard writes, in one update:
//   control/relay_X          true
//   control/relay_X_seconds  whole number 10..30
//   control/relay_X_at       server timestamp (epoch ms)
// The unit times the run with its OWN clock (millis), so a closed browser, a
// wrong phone clock or a lost connection cannot lengthen a run. `_at` is only
// used to refuse a command that is already old. When a run ends, is refused or
// is stale, the unit writes relay_X back to false (retrying until it works).
// Writing false from the dashboard stops a run in progress (Turn off).
//
// The decision logic is pure (no pins, no HTTP) so it can be tested on a PC.
#pragma once
#include <Arduino.h>
#include "json_field.h"
#include "run_limiter.h"

#define MANUAL_MIN_SECONDS      10
#define MANUAL_MAX_SECONDS      (MAX_RUN_MS / 1000UL)
#define MANUAL_STALE_MS         60000ULL   // refuse a command older than this
#define CONTROL_POLL_IDLE_MS    5000UL
#define CONTROL_POLL_ACTIVE_MS  1000UL     // while a run is on or a write-back is pending: Turn off reacts in about 1 s
#define WRITEBACK_RETRY_MS      1000UL

struct RelayCmd {
  bool               flag    = false;
  long               seconds = -1;   // -1 = missing or not a whole number
  unsigned long long at      = 0;    // 0 = missing
};

enum RunEvent { RUN_NONE, RUN_STARTED, RUN_STOPPED_BY_USER, RUN_REFUSED };

struct ManualRun {
  bool               active      = false;
  unsigned long      startMs     = 0;
  unsigned long      durMs       = 0;
  unsigned long long activeAt    = 0;
  unsigned long long lastAt      = 0;      // last command handled
  bool               writeBack   = false;  // relay_X still has to be written false

  RunEvent onCommand(const RelayCmd& c, unsigned long long nowEpochMs, unsigned long nowMs, bool blocked) {
    if (!c.flag) {
      writeBack = false;
      if (active) { active = false; return RUN_STOPPED_BY_USER; }
      return RUN_NONE;
    }
    if (active) {
      if (c.at == activeAt) return RUN_NONE;   // our own run, still going
      active = false;                           // a newer command replaces it
    } else if (c.at != 0 && c.at == lastAt) {
      writeBack = true;                         // already handled; flag is stuck true
      return RUN_NONE;
    }
    lastAt = c.at;
    bool secondsOk = c.seconds >= MANUAL_MIN_SECONDS && c.seconds <= (long)MANUAL_MAX_SECONDS;
    bool fresh = nowEpochMs != 0 && c.at != 0 &&
                 c.at <= nowEpochMs + MANUAL_STALE_MS &&
                 (c.at >= nowEpochMs || nowEpochMs - c.at <= MANUAL_STALE_MS);
    if (!secondsOk || !fresh || blocked) { writeBack = true; return RUN_REFUSED; }
    active   = true;
    startMs  = nowMs;
    durMs    = (unsigned long)c.seconds * 1000UL;
    activeAt = c.at;
    return RUN_STARTED;
  }

  // The unit's own timer. True the moment the run ends.
  bool endIfExpired(unsigned long nowMs) {
    if (active && nowMs - startMs >= durMs) { active = false; writeBack = true; return true; }
    return false;
  }
  // Ended by something else (cap, lock, low tank).
  void end() { if (active) { active = false; writeBack = true; } }
};

// Reads one relay's three fields from the whole `control` object.
inline RelayCmd parseRelayCmd(const String& json, const char* relay) {
  char k[40];
  RelayCmd c;
  c.flag = JsonField::asBool(json, relay, false);

  snprintf(k, sizeof(k), "%s_seconds", relay);
  String s = JsonField::rawValue(json, k);
  bool digits = s.length() > 0 && s.length() <= 3;
  for (unsigned i = 0; digits && i < s.length(); i++) if (s[i] < '0' || s[i] > '9') digits = false;
  c.seconds = digits ? (long)s.toInt() : -1;

  snprintf(k, sizeof(k), "%s_at", relay);
  String a = JsonField::rawValue(json, k);
  bool aDigits = a.length() > 0 && a.length() <= 16;
  for (unsigned i = 0; aDigits && i < a.length(); i++) if (a[i] < '0' || a[i] > '9') aDigits = false;
  c.at = aDigits ? strtoull(a.c_str(), nullptr, 10) : 0ULL;
  return c;
}

enum RelayId { R_LOWLAND, R_HIGHLAND, R_FERT, R_MIST, R_COUNT };

struct ManualControl {
  ManualRun     run[R_COUNT];
  unsigned long lastPollMs  = 0;
  bool          polled      = false;   // the first pass polls at once
  unsigned long lastWriteMs = 0;
  String        control;               // last `control` object read, for the clear-fault flags
  bool          controlNew  = false;

  static const char* name(int i) {
    static const char* n[R_COUNT] = { "relay_lowland", "relay_highland", "relay_fert", "relay_mist" };
    return n[i];
  }

  bool busy() const {
    for (int i = 0; i < R_COUNT; i++) if (run[i].active || run[i].writeBack) return true;
    return false;
  }

  // No network. Call BEFORE the outputs are driven, so an expired run is
  // switched off before anything slow happens.
  void tick(unsigned long nowMs) {
    for (int i = 0; i < R_COUNT; i++)
      if (run[i].endIfExpired(nowMs)) Serial.printf("MANUAL %s done (time up)\n", name(i));
  }

  // The logic turned the run off (cap, lock, low tank): record it, write back.
  void sync(int i, bool stillAllowed) {
    if (run[i].active && !stillAllowed) { run[i].end(); Serial.printf("MANUAL %s ended by the unit\n", name(i)); }
  }

  // Serial simulator only.
  void force(int i, bool on, unsigned long nowMs) {
    run[i].active = on; run[i].startMs = nowMs; run[i].durMs = MAX_RUN_MS; run[i].writeBack = false;
  }

  // Network. Call AFTER the outputs are driven. `db` needs get(path, String&) and put(path, const char*).
  template <class Db>
  void service(Db& db, unsigned long nowMs, unsigned long long epochMs, const bool blocked[R_COUNT]) {
    unsigned long interval = busy() ? CONTROL_POLL_ACTIVE_MS : CONTROL_POLL_IDLE_MS;
    if (!polled || nowMs - lastPollMs >= interval) {
      polled = true;
      lastPollMs = nowMs;
      String payload;
      if (db.get("control", payload)) {
        control = payload;
        controlNew = true;
        for (int i = 0; i < R_COUNT; i++) {
          RunEvent e = run[i].onCommand(parseRelayCmd(payload, name(i)), epochMs, nowMs, blocked[i]);
          if (e == RUN_STARTED)             Serial.printf("MANUAL %s ON for %lu s\n", name(i), run[i].durMs / 1000UL);
          else if (e == RUN_STOPPED_BY_USER) Serial.printf("MANUAL %s OFF (dashboard)\n", name(i));
          else if (e == RUN_REFUSED)         Serial.printf("MANUAL %s refused\n", name(i));
        }
      }
    }
    if (nowMs - lastWriteMs >= WRITEBACK_RETRY_MS) {
      for (int i = 0; i < R_COUNT; i++) {
        if (!run[i].writeBack) continue;
        char path[40];
        snprintf(path, sizeof(path), "control/%s", name(i));
        lastWriteMs = nowMs;
        if (db.put(path, "false")) run[i].writeBack = false;
        break;   // one write per pass keeps each pass short
      }
    }
  }
};