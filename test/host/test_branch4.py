import sys
sys.dont_write_bytecode = True  # keep __pycache__ out of the repo
from fakes import run

run("feature/sensor-fault-status", r'''// Branch 4: tank sensors on, real distances, sensor state sent to the dashboard.
#include "reservoir.h"
#include "check.h"

int main() {
  CHECK("water tank distances", RES_WATER_EMPTY_CM == 65 && RES_WATER_FULL_CM == 30);
  CHECK("fertilizer tank distances", RES_FERT_EMPTY_CM == 53 && RES_FERT_FULL_CM == 23);
  RtdbClient c;
  Reservoir w("water", "low", 1, 2, 66, 30), f("fertilizer", "low", 3, 4, 53, 23);
  w.apply(-1); w.apply(-1); w.apply(-1);
  reservoirService(c, w, f);
  CHECK("sensor notification has its own type", c.body.find("\"type\":\"reservoir_sensor\"") != std::string::npos);
  reservoirService(c, w, f);
  CHECK("dashboard is told the sensor is bad",
        c.path == "reservoirs/water" && c.body.find("\"sensorOk\":false") != std::string::npos);
  CHECK("no made-up level before a good read", c.body.find("level") == std::string::npos);
  w.apply(80); fakeMs += 10000; f.pushedOnce = true; f.lastPushMs = fakeMs;
  reservoirService(c, w, f);
  CHECK("good read sends sensorOk true and the level",
        c.body.find("\"sensorOk\":true") != std::string::npos && c.body.find("\"level\":80.0") != std::string::npos);
  DONE();
}
''')
