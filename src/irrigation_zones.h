// irrigation_zones.h — the SINGLE authoritative evaluateZone() and its
// call site, updateIrrigation(). Copied verbatim from
// "e-Tanim — ESP32 Irrigation Logic (FINALIZED v1.0)" — do not create a
// second evaluateZone() anywhere else in this codebase (Q1).
#pragma once
#include <Arduino.h>
#include "irrigation_types.h"
#include "water_budget.h"

inline void logIfChanged(bool value, bool& lastLogged, const char* label) {
  if (value != lastLogged) {
    Serial.printf("%s %s\n", label, value ? "ON" : "OFF");
    lastLogged = value;
  }
}

// Ends the auto pulse, if one is running, and starts its rest. Every way a pulse
// can end goes through here: Stop level, 30 s cap, low tank, sensor fault, lock.
inline void endPulse(IrrigationCause& cause, ZoneState& state, ZoneRest& rest, unsigned long now) {
  state.autoActive = false;
  if (cause == NONE) return;
  rest.startMs = now;
  rest.ms      = cause == EMERGENCY ? REST_EMERGENCY_MS : REST_NORMAL_MS;
  rest.after   = cause;
  cause        = NONE;
}

// Both valves feed from one pump, and the pump is cut at 30 s. So only one zone
// waters at a time, with the pump off for a moment before the other one starts.
#define PUMP_GAP_MS 2000UL   // provisional

struct PumpShare {
  bool          on    = false;   // the pump output after the last pass
  bool          ran   = false;   // it has run since boot
  unsigned long offMs = 0;

  // Call with the pump output after every pass.
  void note(bool pumpOn) {
    if (on && !pumpOn) { offMs = millis(); ran = true; }
    on = pumpOn;
  }
  // May a zone start? `otherOpen` = the other zone's valve is wanted on.
  bool freeFor(bool selfOpen, bool otherOpen) const {
    if (otherOpen) return false;
    if (selfOpen)  return true;
    return !on && (!ran || millis() - offMs >= PUMP_GAP_MS);
  }
};

void evaluateZone(ZoneState& state, const ZoneReading& reading,
                   const ZoneThresholds& t, float vpdKpa,
                   IrrigationCause& latchedCause,
                   WaterBudget& budget, float waterLimit,
                   EmergencyCapHistory& capHistory,
                   ZoneRest& rest,
                   bool waterSafe,
                   bool pumpFree = true) {   // false = the other zone has the pump

  unsigned long now = millis();
  if (rest.ms && now - rest.startMs >= rest.ms) rest.ms = 0;   // rest over (safe across millis() wrap)

  // ── Water reservoir unsafe: no water to give. Zone off (auto, emergency AND manual),
  // manual override cleared. Returns before the water-budget check, so its timer does not run.
  if (!waterSafe) {
    endPulse(latchedCause, state, rest, now);
    state.finalActive    = false;
    state.manualOverride = false;
    state.sensorFault    = !reading.valid || !reading.soilValid;
    return;
  }

  // ── Fail-safe first: dead sensor fails CLOSED, overrides manual too ──
  if (!reading.valid || !reading.soilValid) {
    endPulse(latchedCause, state, rest, now);
    state.finalActive = false;
    state.manualOverride = false;   // ends a manual run; it must not resume by itself
    state.sensorFault = true;
    return;
  }
  state.sensorFault = false;

  // ── Mechanical lock — checked before anything else, blocks manual too.
  // No auto-expiry; only a dashboard clear-fault command resets this
  // (handled outside this function).
  if (capHistory.mechanicalLock) {
    endPulse(latchedCause, state, rest, now);
    state.finalActive = false;   // manual override intentionally NOT consulted
    return;
  }

  float sm = reading.moisture;  // %FC

  if (sm >= t.smStop) {
    // Stop always wins for AUTO, regardless of VPD.
    endPulse(latchedCause, state, rest, now);
  }
  else if (pumpFree || state.autoActive) {   // a waiting zone latches nothing; it is checked again later
    // A rest blocks every fresh start, except an Emergency during a Normal rest.
    // A pulse already running is not affected by VPD (start gate only).
    bool emergency = sm <= t.smEmergency;
    bool blocked   = rest.ms && !(emergency && rest.after == NORMAL);
    if (emergency && !blocked) {
      latchedCause = EMERGENCY;   // no VPD gate
    } else if (latchedCause == NONE && !blocked && sm <= t.smNormal && vpdKpa >= t.vpdGate) {
      latchedCause = NORMAL;
    }
    state.autoActive = latchedCause != NONE;
  }

  if (!pumpFree && !state.finalActive) state.manualOverride = false;   // manual run refused while waiting

  bool wasOpen       = state.finalActive;
  // Q4: manual override intentionally bypasses Stop AND rest — a
  // human explicitly requesting irrigation is a deliberate action, unlike
  // the mechanical-lock case where the system is protecting against water
  // going somewhere broken with nobody watching.
  state.finalActive  = state.manualOverride || state.autoActive;
  bool justOpened    = state.finalActive && !wasOpen;

  bool capped = waterLimitExceeded(budget, waterLimit, state.finalActive, justOpened);
  if (capped) {
    state.finalActive    = false;
    state.manualOverride = false;  // cap wins over override too — clear it
                                    // so the valve doesn't reopen next tick.

    endPulse(latchedCause, state, rest, now);   // manual-only runs have no cause, so no rest
  }
}

// ─── updateIrrigation() call site — declared as a function here; the
// actual global state (lowlandState, lowlandReading, pin numbers, etc.)
// lives in main.ino since it depends on your sensor-reading and override
// polling, which are wired per-project. ────────────────────────────────────
void updateIrrigation();