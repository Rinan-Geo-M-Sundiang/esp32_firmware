import sys
sys.dont_write_bytecode = True  # keep __pycache__ out of the repo
from fakes import run

run("feature/reservoir-sensors", r'''// Branch 3: one notification when a tank locks because the sensor cannot read.
#include "reservoir.h"
#include "check.h"

int main() {
  Reservoir t("water", "low", 1, 2, 100, 25);
  t.apply(-1); t.apply(-1); CHECK("2 failed reads: no notification", t.safe && !t.notifyPending);
  t.apply(-1);              CHECK("3rd failed read: lock and notify", !t.safe && t.notifyPending);
  t.notifyPending = false; t.apply(-1);
  CHECK("no second notification", !t.notifyPending);
  t.apply(80); t.apply(-1); t.apply(-1); t.apply(-1);
  CHECK("a good read re-arms it", t.notifyPending);
  Reservoir u("water", "low", 1, 2, 100, 25);
  u.apply(10); u.notifyPending = false; u.apply(-1); u.apply(-1); u.apply(-1);
  CHECK("already locked for low level: no extra notification", !u.notifyPending);
  DONE();
}
''')
