// PC tests for the soil calibration PRD. From the repo root:
//   g++ -std=gnu++11 -Itest/host/stubs -Isrc test/host/test_soil.cpp -o /tmp/t && /tmp/t
#include <Arduino.h>
#include "soil.h"
#include "irrigation_zones.h"
#include "misting.h"
#include "firebase_uploader.h"

unsigned long fakeMs = 1000;
WiFiStub WiFi;
std::vector<std::pair<std::string, std::string>> puts_;

static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static bool wrote(const char* path, const char* text = "") {
  for (auto& p : puts_)
    if (p.first.find(path) != std::string::npos && p.second.find(text) != std::string::npos) return true;
  return false;
}

int main() {
  const int pins[3] = {35, 32, 34};

  // Moisture % from raw (PRD table, +/-0.05)
  const float raws[6] = {100, 1000, 1500, 2000, 3300, 4000};
  const float want[6][3] = {{100,100,100},{75.30f,77.43f,83.70f},{52.84f,55.32f,59.49f},
                            {43.44f,46.06f,49.35f},{34.23f,37.00f,39.42f},{32.17f,34.97f,37.20f}};
  for (int r = 0; r < 6; r++) for (int p = 0; p < 3; p++) {
    SoilReading s = soilConvert(pins[p], raws[r]);
    CHECK(s.ok && fabsf(s.moisture - want[r][p]) <= 0.05f);
  }
  // Raw at each threshold (+/-0.2)
  const float th[4] = {60, 70, 75, 80};
  const float at[4][3] = {{1281,1345,1482},{1079,1117,1220},{1004,1035,1127},{941,966,1049}};
  for (int t = 0; t < 4; t++) for (int p = 0; p < 3; p++)
    CHECK(fabsf(soilConvert(pins[p], at[t][p]).moisture - th[t]) <= 0.2f);
  // Faults
  for (int p = 0; p < 3; p++) {
    for (float bad : {0.0f, 99.0f, 4001.0f, 4095.0f}) CHECK(!soilConvert(pins[p], bad).ok);
    CHECK(soilConvert(pins[p], 100).ok && soilConvert(pins[p], 4000).ok);
  }

  // One bad lowland soil sensor faults lowland soil only; DHT validity is separate
  SensorSet good = {25, 60, 65, true, true}, bad = {33, 60, 65, true, false};
  SensorSet low[2] = {good, bad}, high[1] = {good};
  ZoneReading l = zoneFrom(ZoneReading(), low, 2), h = zoneFrom(ZoneReading(), high, 1);
  CHECK(l.valid && !l.soilValid);
  CHECK(h.valid && h.soilValid);

  // Highland soil fault: misting still works, irrigation does not
  SensorSet hbad[1] = {bad};
  ZoneReading hf = zoneFrom(ZoneReading(), hbad, 1);
  CHECK(hf.valid && !hf.soilValid && hf.temperature == 33);
  MistingController mist;
  CHECK(mist.decide(hf, true));

  // Soil fault stops automatic and manual irrigation, and ends the manual run
  ZoneState st; st.manualOverride = true;
  IrrigationCause cause = NONE; WaterBudget bud; EmergencyCapHistory cap; ZoneRest rest;
  ZoneReading dry = {50, 25, 60, true, false};
  evaluateZone(st, dry, highlandThresh, 1.0f, cause, bud, 1.0f, cap, rest, true);
  CHECK(!st.finalActive && !st.manualOverride && st.sensorFault);
  dry.soilValid = true;                      // next good read: irrigation allowed again
  evaluateZone(st, dry, highlandThresh, 1.0f, cause, bud, 1.0f, cap, rest, true);
  CHECK(st.finalActive && !st.sensorFault);

  // Average leaves out faulted sets; none good = no number
  SensorSet mix[3] = {{25,60,40,true,false}, {25,60,70,true,true}, {25,60,80,true,true}};
  CHECK(fabsf(soilAverage(mix, 3) - 75) < 0.001f);
  SensorSet none[1] = {bad};
  CHECK(isnan(soilAverage(none, 1)));

  // Upload: faulted set skips sensors/*, no moisture average, temp/hum continue
  RtdbClient db("https://x", "s");
  CHECK(db.resolveSystemId("CODE"));
  float t[3] = {25,25,25}, hu[3] = {60,60,60}, m[3] = {0,0,0};
  bool ok[3] = {false,false,false};
  uploadOrBuffer(db, 25, 60, NAN, t, hu, m, ok);
  CHECK(wrote("averages/temperature") && wrote("averages/humidity"));
  CHECK(!wrote("averages/moisture") && !wrote("sensors/"));

  // Offline readings drained later must not write moisture at all
  WiFi.state = 0; uploadOrBuffer(db, 26, 61, 70, t, hu, m, ok);
  WiFi.state = WL_CONNECTED; puts_.clear();
  uploadOrBuffer(db, 25, 60, NAN, t, hu, m, ok);
  CHECK(wrote("averages/temperature", "26.00"));
  CHECK(!wrote("averages/moisture"));

  printf("%d checks, %d failed\n", checks, fails);
  return fails ? 1 : 0;
}
