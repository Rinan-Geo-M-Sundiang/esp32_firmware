import sys
sys.dont_write_bytecode = True  # keep __pycache__ out of the repo
from fakes import run

run("feature/rests-ranges-reservoir", r'''// Branch 2: rests, range checks, reservoir low levels, config retry.
#include "irrigation_zones.h"
#include "misting.h"
#include "config_types.h"
#include "reservoir.h"
#include "polled_config.h"
#include "check.h"

const unsigned long MIN = 60000UL;

struct Zone {
  ZoneState s; IrrigationCause c = NONE; WaterBudget b; EmergencyCapHistory h; ZoneRest r;
  bool at(float moisture) {
    ZoneReading rd{moisture, 30, 50, true, true};
    evaluateZone(s, rd, {70, 60, 80, 0.6f}, 1.0f, c, b, 1.0f, h, r, true);
    return s.finalActive;
  }
};

int main() {
  { Zone z;
    CHECK("normal dry soil starts water", z.at(65));
    fakeMs += 5000; CHECK("wet soil stops water", !z.at(85));
    fakeMs += 9 * MIN; CHECK("9 min later: still resting", !z.at(65));
    fakeMs += 1 * MIN; CHECK("10 min later: may water again", z.at(65)); }
  { Zone z;
    z.at(65); z.at(85);
    CHECK("emergency may start during a normal rest", z.at(50));
    z.at(85); fakeMs += 29 * MIN; CHECK("29 min after emergency: still resting", !z.at(50));
    fakeMs += 1 * MIN; CHECK("30 min after emergency: may water again", z.at(50)); }
  { Zone z;
    z.at(65); z.at(85); z.s.manualOverride = true;
    CHECK("manual run ignores the rest", z.at(65)); }

  { Pump p("mist", 1, 2); MistingController m; ZoneReading hot{65, 36, 50, true};
    m.update(p, hot, true);                    CHECK("hot air starts misting", p.isOn);
    fakeMs += 30000; m.update(p, hot, true);   CHECK("misting stops at 30 s", !p.isOn);
    fakeMs += 4 * MIN; m.update(p, hot, true); CHECK("4 min later: still resting", !p.isOn);
    fakeMs += 1 * MIN; m.update(p, hot, true); CHECK("5 min later: mists again", p.isOn); }

  ZoneThresholds good{70, 60, 80, 0.6f};
  auto th = [&](const char* j) { return parseZoneThresholds(j, good).smStop; };
  CHECK("good thresholds are used", th("{\"smNormal\":65,\"smEmergency\":55,\"smStop\":85}") == 85);
  CHECK("out of range is ignored", th("{\"smStop\":95}") == 80);
  CHECK("text is not a number", th("{\"smStop\":\"85\"}") == 80);
  CHECK("wrong order is ignored", th("{\"smNormal\":65,\"smEmergency\":75,\"smStop\":85}") == 80);
  MistConfig mc = parseMistConfig("{\"tempOn\":99,\"humidityOn\":60}", MIST_DEFAULTS);
  CHECK("misting is checked field by field", mc.tempOn == 32 && mc.humidityOn == 60);
  FertSchedule fs{6, 0, 6, 15, {}, 20};
  CHECK("bad fertilizer time ignores the schedule",
        parseFertSchedule("{\"startHour\":25,\"startMinute\":0,\"endHour\":7,\"endMinute\":0}", fs).startHour == 6);

  ReservoirLow low = parseReservoirLow("{\"water\":40,\"fertilizer\":99}", {30, 30});
  CHECK("low level is read per tank", low.water == 40 && low.fertilizer == 30);
  Reservoir t("water", "low", 1, 2, 100, 25); t.lowPct = 40;
  t.apply(40); CHECK("tank locks at the low level", !t.safe);
  t.apply(44); CHECK("stays locked below low + 5", !t.safe);
  t.apply(45); CHECK("unlocks at low + 5", t.safe);

  RtdbClient c; c.ok = false;
  PolledConfig<int> cfg(c, "x", 1000, [](RtdbClient& r) { return r.ok ? 7 : 1; }, 1);
  fakeMs += 1000; cfg.poll(); c.ok = true; fakeMs += 1000; cfg.poll();
  CHECK("failed config fetch is retried", cfg.value() == 7);
  DONE();
}
''')
