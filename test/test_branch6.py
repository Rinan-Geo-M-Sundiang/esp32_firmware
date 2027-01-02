import sys
sys.dont_write_bytecode = True  # keep __pycache__ out of the repo
from fakes import run

run("shared pump and fertilizer default", r'''// One zone at a time on the shared pump; default fertilizer schedule.
#include "irrigation_zones.h"
#include "config_types.h"
#include "load.h"
#include "check.h"

struct Zone {
  ZoneState s; IrrigationCause c = NONE; WaterBudget b; EmergencyCapHistory h; ZoneRest r;
  float moisture = 90;
};
Zone lo, hi;
PumpShare share;
Load vLo("lo", 1), vHi("hi", 2), pump("pump", 3);
unsigned long loMs = 0, hiMs = 0, both = 0, dryRun = 0;

void eval(Zone& z, bool free) {
  ZoneReading rd{z.moisture, 30, 50, true, true};
  evaluateZone(z.s, rd, {70, 60, 80, 0.6f}, 1.0f, z.c, z.b, 1.0f, z.h, z.r, true, free);
}
void run_for(unsigned long ms) {
  for (unsigned long t = 0; t < ms; t += 100) {
    fakeMs += 100;
    eval(lo, share.freeFor(lo.s.finalActive, hi.s.finalActive));
    eval(hi, share.freeFor(hi.s.finalActive, lo.s.finalActive));
    bool a = vLo.drive(lo.s.finalActive), b = vHi.drive(hi.s.finalActive);
    bool p = pump.drive(a || b);
    share.note(p);
    if (a && p) loMs += 100;
    if (b && p) hiMs += 100;
    if (a && b) both += 100;
    if ((a || b) && !p) dryRun += 100;
  }
}

int main() {
  lo.moisture = 65; run_for(20000);
  hi.moisture = 65; run_for(9000);
  CHECK("highland waits while lowland waters", !hi.s.finalActive && hi.c == NONE);
  run_for(60000);
  CHECK("lowland gets its full 30 s", loMs >= 29900 && loMs <= 30100);
  CHECK("highland then gets its full 30 s", hiMs >= 29900 && hiMs <= 30100);
  CHECK("valves never open together", both == 0);
  CHECK("no valve open with the pump off", dryRun == 0);

  lo = Zone(); hi = Zone(); share = PumpShare(); fakeMs += 100000; run_for(100);
  lo.moisture = 65; run_for(1000);
  hi.s.manualOverride = true; run_for(100);
  CHECK("manual run on the other zone is refused", !hi.s.manualOverride && !hi.s.finalActive);
  hi.moisture = 65; lo.moisture = 85; run_for(1500);
  CHECK("pump stays off during the gap", !hi.s.finalActive && !share.on);
  run_for(1000);
  CHECK("waiting zone starts after the gap", hi.s.finalActive);

  CHECK("default fertilizer run is 20 s", FERT_DEFAULT.durationSec == 20);
  CHECK("nothing saved keeps the default", parseFertSchedule("null", FERT_DEFAULT).durationSec == 20);
  CHECK("old saved schedule still uses its end time",
        parseFertSchedule("{\"startHour\":6,\"startMinute\":0,\"endHour\":6,\"endMinute\":15}", FERT_DEFAULT).durationSec == 0);
  DONE();
}
''')