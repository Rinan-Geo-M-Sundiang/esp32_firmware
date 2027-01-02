import sys
sys.dont_write_bytecode = True  # keep __pycache__ out of the repo
from fakes import FAKES, run

FAKES["Preferences.h"] = r'''#pragma once
#include <map>
#include <string>
struct Preferences {
  static std::map<std::string, int>& m() { static std::map<std::string, int> x; return x; }
  bool begin(const char*, bool) { return true; } void end() {}
  int getInt(const char* k, int d) { return m().count(k) ? m()[k] : d; }
  void putInt(const char* k, int v) { m()[k] = v; }
};
'''

run("feature/failure-check", r'''
#include "failure_check.h"
#include "check.h"

static void feed(ZoneCheck& z, float v) { for (int i = 0; i < 12; i++) z.sample(v, true); }
// One auto pulse: a minute at `before`, the pulse, a rest at `after`, rest ends.
static void pulse(ZoneCheck& z, IrrigationCause c, float before, float after,
                  bool water = true, bool manual = false) {
  feed(z, before);
  z.update(c, before, 80, true, true, false, false, 100);
  z.update(NONE, before, 80, true, water, false, false, 100);
  z.update(NONE, before, 80, true, true, manual, false, 100);
  feed(z, after);
  z.update(NONE, after, 80, true, true, false, true, 100);
}

int main() {
  { ZoneCheck z; pulse(z, EMERGENCY, 50, 50.5f); pulse(z, EMERGENCY, 50, 50);
    CHECK("two failures do not lock", !z.f.locked && z.f.failA == 2);
    pulse(z, EMERGENCY, 50, 50); CHECK("third Emergency failure locks", z.f.locked); }
  { ZoneCheck z; for (int i = 0; i < 4; i++) pulse(z, NORMAL, 65, 65.5f);
    CHECK("rise of 0.5 is a Normal failure", z.f.failB == 4 && !z.f.locked);
    pulse(z, NORMAL, 65, 65.5f); CHECK("fifth Normal failure locks", z.f.locked); }
  { ZoneCheck z; pulse(z, EMERGENCY, 50, 50); pulse(z, NORMAL, 65, 66);
    CHECK("a good result resets both counts", z.f.failA == 0 && z.f.failB == 0); }
  { ZoneCheck z; pulse(z, EMERGENCY, 50, 50);
    pulse(z, EMERGENCY, 50, 50, true, true); CHECK("manual run in the rest: no verdict", z.f.failA == 1);
    pulse(z, EMERGENCY, 50, 50, false);      CHECK("cut by the tank: no verdict", z.f.failA == 1);
    feed(z, 50); z.update(EMERGENCY, 50, 80, true, true, false, false, 1);
    z.update(NONE, 80, 80, true, true, false, false, 1);
    CHECK("reaching Stop is a pass", z.f.failA == 0); }
  { ZoneCheck z; feed(z, 65); z.update(NORMAL, 65, 80, true, true, false, false, 1);
    z.update(NONE, 65, 80, true, true, false, false, 1); feed(z, 65);
    z.update(EMERGENCY, 59, 80, true, true, false, false, 1);
    CHECK("Emergency judges the pending Normal pulse", z.f.failB == 1 && z.cause == EMERGENCY); }
  { ZoneCheck z; feed(z, 65); z.update(NORMAL, 65, 80, true, true, false, false, 1);
    z.update(NONE, 65, 80, true, true, false, false, 1); z.sample(65, true);
    z.update(EMERGENCY, 59, 80, true, true, false, false, 1);
    CHECK("under 1 minute of rest: no verdict", z.f.failB == 0); }
  { ZoneCheck z; for (int i = 0; i < 3; i++) pulse(z, EMERGENCY, 50, 50); z.f.save("low");
    ZoneCheck y; y.f.load("low"); CHECK("lock survives a reboot", y.f.locked && y.f.failA == 3);
    y.clear(); CHECK("Clear fault resets", !y.f.locked && y.f.failA == 0); }
  { MistCheck m;
    auto cycle = [&](float h1, float t1) {
      for (int i = 0; i < 12; i++) m.sample(60, 34, true);
      m.update(true, true, true, true, true, false, true, 1);
      m.update(false, true, true, true, true, false, false, 1);
      for (int i = 0; i < 12; i++) m.sample(h1, t1, true);
      m.update(false, true, true, true, true, false, true, 1);
    };
    cycle(60, 33); CHECK("either reading passes when both triggered", m.f.failA == 0);
    for (int i = 0; i < 5; i++) cycle(60.5f, 34);
    CHECK("5 misting failures lock", m.f.locked); }
  DONE();
}
''')