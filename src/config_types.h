// config_types.h — the value types fetched from RTDB, their fetch
// functions (Arduino-only, need RtdbClient/WiFi), and the PURE
// trigger-decision functions each Pump uses (portable — no Arduino
// dependency, so they compile in a native unit test build).
#pragma once
#include <time.h>
#include "json_field.h"  // JsonField::asFloat is used by the pure
                          // parseZoneThresholds() below, which is outside
                          // the #ifdef ARDUINO guard — must not depend on
                          // some other file including json_field.h first.

#ifdef ARDUINO
  #include <Arduino.h>
  #include "rtdb_client.h"
#endif

// ─── Fertilizer schedule (single pump, shared window) ──────────────────────
struct FertSchedule {
  int  startHour;
  int  startMinute;
  int  endHour;
  int  endMinute;
  bool days[7]; // tm_wday order: Sun..Sat
  int  durationSec; // 10 to 30; 0 = older saved schedule that has an end time
};

// Used until a schedule is saved. Same as the dashboard: 06:00 Mon/Wed/Fri, 20 s.
static const FertSchedule FERT_DEFAULT = { 6, 0, 6, 15, { false, true, false, true, false, true, false }, 20 };

// Pure — any time field that is not a whole number in range ignores the whole
// schedule and keeps `lastGood`. No durationSec = older schedule with an end time.
inline FertSchedule parseFertSchedule(const String& payload, const FertSchedule& lastGood) {
  if (payload == "null" || payload.length() == 0) return lastGood;

  FertSchedule r = { 6, 0, 6, 15, { false, true, false, true, false, true, false }, 0 };
  bool ok = JsonField::readWhole(payload, "startHour",   0, 23, r.startHour)
         && JsonField::readWhole(payload, "startMinute", 0, 59, r.startMinute)
         && JsonField::readWhole(payload, "endHour",     0, 23, r.endHour)
         && JsonField::readWhole(payload, "endMinute",   0, 59, r.endMinute);
  // 0 means "not present", so a stored 0 has to be refused separately.
  if (JsonField::rawValue(payload, "durationSec").length() > 0)
    ok = ok && JsonField::readWhole(payload, "durationSec", 10, 30, r.durationSec);
  if (!ok) return lastGood;

  const char* const names[7] = { "sun", "mon", "tue", "wed", "thu", "fri", "sat" };
  for (int i = 0; i < 7; i++) r.days[i] = JsonField::asBool(payload, names[i], r.days[i]);
  return r;
}

#ifdef ARDUINO
inline FertSchedule fetchFertSchedule(RtdbClient& client) {
  static FertSchedule lastGood = FERT_DEFAULT;

  String payload;
  if (!client.get("config/fert_schedule", payload)) return lastGood;
  Serial.printf("FERT_SCHED_RAW: %s\n", payload.c_str());

  lastGood = parseFertSchedule(payload, lastGood);
  return lastGood;
}
#endif

// Pure — takes `now` as a parameter instead of calling time() itself, so
// it can be driven with a fixed clock in an off-device unit test. No
// Arduino dependency: time_t/localtime_r are standard C, available on
// your laptop's compiler too.
inline bool isFertScheduleActiveNow(const FertSchedule& s, time_t now) {
  if (now < 1000000000L) return false; // NTP not synced yet — fail-safe: no fire

  struct tm timeinfo;
  localtime_r(&now, &timeinfo);

  if (!s.days[timeinfo.tm_wday]) return false;

  int nowMinutes   = timeinfo.tm_hour * 60 + timeinfo.tm_min;
  int startMinutes = s.startHour * 60 + s.startMinute;
  int endMinutes   = s.endHour   * 60 + s.endMinute;

  // Timed run: from the start time for durationSec seconds.
  if (s.durationSec > 0) {
    int elapsed = nowMinutes * 60 + timeinfo.tm_sec - startMinutes * 60;
    return elapsed >= 0 && elapsed < s.durationSec;
  }

  if (startMinutes <= endMinutes) {
    return nowMinutes >= startMinutes && nowMinutes < endMinutes;
  }
  return nowMinutes >= startMinutes || nowMinutes < endMinutes; // crosses midnight
}

// Time left in the current timed run, so the pump's hardware timer can end it
// even while loop() is blocked. 0 = not in a timed run.
inline unsigned long fertScheduleLeftMs(const FertSchedule& s, time_t now) {
  if (s.durationSec <= 0 || !isFertScheduleActiveNow(s, now)) return 0;
  struct tm t;
  localtime_r(&now, &t);
  int elapsed = (t.tm_hour - s.startHour) * 3600 + (t.tm_min - s.startMinute) * 60 + t.tm_sec;
  return (unsigned long)(s.durationSec - elapsed) * 1000UL;
}

// Production convenience — reads the real clock, delegates to the pure
// form. Portable (time() is standard C), but deliberately NOT what tests
// call — tests always pass an explicit `now` so they stay deterministic.
inline bool isFertScheduleActiveNow(const FertSchedule& s) {
  time_t now;
  time(&now);
  return isFertScheduleActiveNow(s, now);
}

// Pure — legacy two-source version, kept for reference only.
inline bool decideFertPump(const FertSchedule& s, time_t now,
                            int activeSource, int thisPumpSource) {
  return isFertScheduleActiveNow(s, now) && activeSource == thisPumpSource;
}

// Pure — single-pump version actually used by main.ino now. Fires
// whenever the shared schedule window is open.
inline bool decideFertilizer(const FertSchedule& s, time_t now) {
  return isFertScheduleActiveNow(s, now);
}

// Dual-zone threshold parsing (parseZoneThresholds / fetchZoneThresholds)
// moved to irrigation_types.h — it needs the ZoneThresholds type, which
// isn't defined yet at this point in main.ino's include order. See the
// note at the bottom of irrigation_types.h.