// pump.h — ONE pump module, instantiated three times.
//
// Before: pump 1 (updateRelay) and pumps 2/3 (updateFertPumps) each carried
// their own override flag, their own on/off state, and their own
// state-change logging as separate globals and separate functions. A fix to
// one pump's override/logging behavior did not fix the identical bug in the
// other two.
//
// Now: override-wins-over-auto, relay+solenoid actuation, and change
// logging live here once. Callers only ever pass in `autoDecision` — the
// result of a pure decide*() call from config_types.h — so Pump itself
// never has to know whether that decision came from a threshold or a
// schedule.
#pragma once
#include <Arduino.h>
#include "load.h"

struct Pump {
  const char* name;
  Load load;             // active-low pin(s): LOW = on. Enforces the 30 s ceiling.
  bool overrideActive = false;
  bool isOn           = false;

  // Explicit constructor — required because the private _lastLogged*
  // fields below disqualify Pump from being a plain aggregate, so
  // Pump p = { "name", pin, pin } (brace-init) no longer compiles without
  // this. Keeps the same call-site syntax you already have in main.ino.
  Pump(const char* n, int relay, int solenoid)
    : name(n), load(n, relay, solenoid) {}

  void begin() { load.begin(); }   // pins off on boot

  // `autoDecision` = what auto mode wants right now (from decideIrrigation()
  // or decideFertPump()). Override, when active, always wins.
  // `autoLeftMs` / `overrideLeftMs` = time left in that run (0 = only the 30 s ceiling).
  void update(bool autoDecision, unsigned long autoLeftMs = 0, unsigned long overrideLeftMs = 0) {
    if (overrideActive != _lastLoggedOverride) {
      if (overrideActive) Serial.printf("%s ON  (dashboard override)\n", name);
      _lastLoggedOverride = overrideActive;
    }

    bool desired = overrideActive ? true : autoDecision;

    // The only place the pins are written. Returns false once the 30 s ceiling cuts the run.
    bool on = load.drive(desired, overrideActive ? overrideLeftMs : autoLeftMs);
    if (load.takeTrip()) Serial.printf("%s CUT by the run timer\n", name);

    if (on != _lastLoggedOn) {
      Serial.printf("%s %s  (%s)\n", name, on ? "ON" : "OFF",
                    overrideActive ? "override" : "auto");
      _lastLoggedOn = on;
    }

    isOn = on;
  }

private:
  bool _lastLoggedOn       = false;
  bool _lastLoggedOverride = false;
};