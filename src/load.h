// load.h — one switched load (one or two active-LOW pins) with the 30 s ceiling.
//
// Every pump and valve pin is written ONLY through Load::drive(), so nothing
// can hold an output on for more than MAX_RUN_MS, whatever the rest of the
// firmware is doing. Two layers:
//   1. drive() checks the ceiling on every loop pass.
//   2. A one-shot hardware timer (esp_timer) cuts the pins at the ceiling even
//      if loop() is blocked in a slow HTTP call. The pin write and the trip
//      flag are changed inside one critical section, so drive() cannot switch
//      the pin back on in the gap.
#pragma once
#include <Arduino.h>
#include <esp_timer.h>
#include "run_limiter.h"

class Load {
public:
  Load(const char* name, int pinA, int pinB = -1) : _name(name), _a(pinA), _b(pinB) {}

  void begin() {
    pinMode(_a, OUTPUT);
    if (_b >= 0 && _b != _a) pinMode(_b, OUTPUT);
    _write(false);
    esp_timer_create_args_t args = {};
    args.callback        = &Load::_deadlineCb;
    args.arg             = this;
    args.dispatch_method = ESP_TIMER_TASK;
    args.name            = "load_cap";
    _timerOk = (esp_timer_create(&args, &_timer) == ESP_OK);
    if (!_timerOk) Serial.printf("LOAD %s: hardware timer unavailable, loop check only\n", _name);
  }

  // `want` = what the logic asks for. Returns whether the output is really on.
  bool drive(bool want, unsigned long leftMs = 0) {
    unsigned long now = millis();
    bool wasOn, allow, arm = false, disarm = false;
    portENTER_CRITICAL(&_mux());
    wasOn = _lim.on;
    unsigned long oldEnd = _lim.endMs;
    allow = _lim.step(want, now, leftMs);
    _write(allow);
    if (_lim.tripped) _tripPending = true;
    portEXIT_CRITICAL(&_mux());
    if (allow && (!wasOn || _lim.endMs != oldEnd)) arm = true;   // new run or new end time
    if (!allow && wasOn) disarm = true;
    if (_timerOk) {
      if (arm) {
        if (wasOn) esp_timer_stop(_timer);
        esp_timer_start_once(_timer, (uint64_t)(_lim.endMs - now) * 1000ULL);
      }
      if (disarm) esp_timer_stop(_timer);
    }
    return allow;
  }

  bool isOn() const { return _lim.on; }

  // True once per trip, so the caller can log it from the main task.
  bool takeTrip() {
    bool t;
    portENTER_CRITICAL(&_mux());
    t = _tripPending && _lim.tripped;
    _tripPending = false;
    portEXIT_CRITICAL(&_mux());
    return t;
  }
  const char* name() const { return _name; }

private:
  const char*      _name;
  int              _a, _b;
  RunLimiter       _lim;
  volatile bool    _tripPending = false;
  esp_timer_handle_t _timer = nullptr;
  bool             _timerOk = false;

  static portMUX_TYPE& _mux() { static portMUX_TYPE m = portMUX_INITIALIZER_UNLOCKED; return m; }

  void _write(bool on) {
    digitalWrite(_a, on ? LOW : HIGH);
    if (_b >= 0 && _b != _a) digitalWrite(_b, on ? LOW : HIGH);
  }

  static void _deadlineCb(void* arg) {
    Load* self = static_cast<Load*>(arg);
    unsigned long now = millis();
    portENTER_CRITICAL(&_mux());
    if (self->_lim.deadline(now)) { self->_write(false); self->_tripPending = true; }
    portEXIT_CRITICAL(&_mux());
  }
};