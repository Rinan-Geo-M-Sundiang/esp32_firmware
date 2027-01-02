// main.ino — Guarden ESP32
//
// Irrigation subsystem: dual-zone (lowland/highland), threshold + VPD
// gated, with fault escalation — see irrigation_zones.h /
// irrigation_types.h (finalized v1.0, supersedes the old single-zone
// threshold model that used to live in config_types.h's decideIrrigation()
// — that function is left in place, unused, for reference/rollback only).
//
// Fertilizer subsystem: single pump (one relay, one solenoid), fires
// whenever the shared schedule window is open. No source selection.
#include <DHT.h>

// ─── SIMULATION MODE ────────────────────────────────────────────────────────
// Set to 1 to drive all sensor readings + manual overrides from the Serial
// Monitor instead of real DHT22/soil hardware and Firebase. Sensors don't
// even need to be wired in this mode. Set back to 0 for real deployment —
// nothing else in this file needs to change.
#define SIMULATE_SENSORS 0

#include "rtdb_client.h"
#include "config_types.h"      // FertSchedule / decideFertilizer (fertilizer only)
#include "polled_config.h"
#include "pump.h"               // fertilizer and misting pumps
#include "load.h"               // every pin write goes through Load (30 s ceiling)
#include "manual_run.h"          // manual runs from the dashboard
#include "firebase_uploader.h"
#include "irrigation_types.h"
#include "water_budget.h"
#include "vpd.h"
#include "irrigation_zones.h"
#include "misting.h"
#include "reservoir.h"
#include "soil.h"
#include "humidity_cal.h"
#include "failure_check.h"

// ─── Pin definitions (original wiring) ──────────────────────────────────────
// DHT22 sensors
#define DHT_PIN_1   16   // sensor 1 — lowland, tomato
#define DHT_PIN_2   17   // sensor 2 — lowland, eggplant (averaged with sensor 1)
#define DHT_PIN_3   19   // sensor 3 — highland, bell pepper

// Soil moisture sensors (analog inputs)
#define SOIL_PIN_1  35   // sensor 1 — lowland, tomato
#define SOIL_PIN_2  32   // sensor 2 — lowland, eggplant
#define SOIL_PIN_3  34   // sensor 3 — highland, bell pepper

// Irrigation relays (active-LOW)
#define RELAY_PIN             26  // relay 1 — shared water pump, fires if either zone is open
#define SOLENOID_PIN_LOWLAND  27  // relay 2 — lowland solenoid
#define SOLENOID_PIN_HIGHLAND 25  // relay 3 — highland solenoid

// Fertilizer pump — single pump, single relay, single solenoid.
#define RELAY_PIN_FERT     33     // relay 4 — fertilizer
#define SOLENOID_PIN_FERT  33

// Misting pump — single load (pump + solenoid on one relay), like fertilizer.
// GPIO 18: free output pin that is not used by any other signal, is not a
// boot-strapping pin (so the relay cannot glitch at reset), and sits next to
// GPIO 19 (the highland DHT22) — misting is a highland function, so the wiring
// stays short. Spare clean outputs if you ever need another: 23, 22, 21.
#define RELAY_PIN_MIST     18
#define SOLENOID_PIN_MIST  21

// Reservoir level sensors (JSN-SR04T). ECHO lines go through a 1k/2k divider (hardware).
// GPIO 36 and 39 are input-only pins, which is what an ECHO line needs.
#define RES_WATER_TRIG_PIN 23
#define RES_WATER_ECHO_PIN 36
#define RES_FERT_TRIG_PIN  22
#define RES_FERT_ECHO_PIN  39

// Are the JSN-SR04T sensors fitted? In a simulation build (SIMULATE_SENSORS 1) they are assumed NOT
// fitted: the tanks read as simulated-full, so empty echo pins cannot lock the system.
// Bench-testing real JSNs in a simulation build? Set this to 1. (LEVEL / WATER still work either way.)
#define RES_SENSORS_CONNECTED 0
#ifndef RES_SENSORS_CONNECTED
  #define RES_SENSORS_CONNECTED (!SIMULATE_SENSORS)
#endif


#define DHT_TYPE DHT22
DHT dht1(DHT_PIN_1, DHT_TYPE);
DHT dht2(DHT_PIN_2, DHT_TYPE);
DHT dht3(DHT_PIN_3, DHT_TYPE);

// ─── Timing (ms) ────────────────────────────────────────────────────────────
#define SENSOR_INTERVAL                5000UL
#define UPLOAD_INTERVAL               10000UL
#define CONFIG_POLL_INTERVAL          15000UL

// ─── RTDB client ────────────────────────────────────────────────────────────
RtdbClient rtdb(FIREBASE_DB_URL, FIREBASE_SECRET);

// ─── Fertilizer pump (single pump — one relay, one solenoid) ───────────────
Pump pumpFertilizer("PUMP2(fertilizer)", RELAY_PIN_FERT, SOLENOID_PIN_FERT);

// ─── Misting pump + controller (highland; config/misting) ──────────────────
Pump pumpMist("PUMP3(misting)", RELAY_PIN_MIST, SOLENOID_PIN_MIST);
MistingController mistingCtrl;
PolledConfig<MistConfig> mistCfg(rtdb, "config/misting_updated",
    CONFIG_POLL_INTERVAL,
    [](RtdbClient& c) { return fetchMistConfig(c, "config/misting", mistCfg.value()); },
    MIST_DEFAULTS);

// Reservoir lock (reservoir.h). waterReservoirSafe follows the water tank; irrigation and
// misting read it. fertilizerReservoirSafe follows the fertilizer tank (fertilizer pump only).
bool waterReservoirSafe      = true;
bool fertilizerReservoirSafe = true;
Reservoir waterRes("water", "Water reservoir is at low capacity",
                   RES_WATER_TRIG_PIN, RES_WATER_ECHO_PIN, RES_WATER_EMPTY_CM, RES_WATER_FULL_CM);
Reservoir fertRes("fertilizer", "Fertilizer reservoir is at low capacity",
                  RES_FERT_TRIG_PIN, RES_FERT_ECHO_PIN, RES_FERT_EMPTY_CM, RES_FERT_FULL_CM);

PolledConfig<ReservoirLow> reservoirLowCfg(rtdb, "config/reservoir_low_updated",
    CONFIG_POLL_INTERVAL,
    [](RtdbClient& c) { return fetchReservoirLow(c, reservoirLowCfg.value()); },
    ReservoirLow{ RES_LOW_DEFAULT_PCT, RES_LOW_DEFAULT_PCT });

PolledConfig<FertSchedule> fertScheduleCfg(rtdb, "config/fert_schedule_updated",
                                          CONFIG_POLL_INTERVAL, fetchFertSchedule, FERT_DEFAULT);

// ─── Dual-zone irrigation thresholds, polled from RTDB (config/thresholds,
// config/thresholds_highland). Each lambda already knows its own RTDB path
// and default struct, so no separate fetchLowlandThresholds()/
// fetchHighlandThresholds() wrapper functions are needed. ──────────────────
PolledConfig<ZoneThresholds> lowlandThreshCfg(rtdb, "config/thresholds_updated",
    CONFIG_POLL_INTERVAL,
    [](RtdbClient& c) { return fetchZoneThresholds(c, "config/thresholds", lowlandThreshCfg.value()); },
    lowlandThresh);
PolledConfig<ZoneThresholds> highlandThreshCfg(rtdb, "config/thresholds_highland_updated",
    CONFIG_POLL_INTERVAL,
    [](RtdbClient& c) { return fetchZoneThresholds(c, "config/thresholds_highland", highlandThreshCfg.value()); },
    highlandThresh);

// ─── Irrigation zone state (dual-zone, finalized logic) ────────────────────
ZoneState lowlandState;
ZoneState highlandState;
ZoneReading lowlandReading  = { 0, 0, 0, false, false };
ZoneReading highlandReading = { 0, 0, 0, false, false };

IrrigationCause lowlandCause  = NONE;
IrrigationCause highlandCause = NONE;

EmergencyCapHistory lowlandCapHistory;
EmergencyCapHistory highlandCapHistory;

ZoneRest lowlandRest;
ZoneRest highlandRest;

WaterBudget lowlandBudget;
WaterBudget highlandBudget;

// Failure check (failure_check.h): owns the irrigation and misting locks.
ZoneCheck lowlandCheck;
ZoneCheck highlandCheck;
MistCheck mistCheck;

unsigned long epochSeconds() { return (unsigned long)(firebaseEpochMs() / 1000ULL); }

// Manual runs from the dashboard (control/relay_*, _seconds, _at) — see manual_run.h.
ManualControl manual;

// Irrigation outputs. Each pin is written only through its Load, which cuts any
// run at 30 s. The shared water pump runs while either valve is on.
Load loadWaterPump("WATER_PUMP",     RELAY_PIN);
Load loadLowland  ("LOWLAND_VALVE",  SOLENOID_PIN_LOWLAND);
Load loadHighland ("HIGHLAND_VALVE", SOLENOID_PIN_HIGHLAND);
PumpShare pumpShare;   // one zone at a time (irrigation_zones.h)

bool lastLoggedLowlandFault  = false;
bool lastLoggedHighlandFault = false;
bool lastLoggedLowland       = false;
bool lastLoggedHighland      = false;
bool lastLoggedPump          = false;

// ─── Runtime sensor state ───────────────────────────────────────────────────
unsigned long lastSensorRead          = 0;
unsigned long lastUpload              = 0;
unsigned long lastReservoirRead        = 0;

#define NUM_SENSOR_SETS 3
// Defaults chosen so nothing faults/triggers before you send a command:
// 77% moisture sits above BOTH zones' smNormal ceiling (lowland 70,
// highland 75) and below smStop (80) for both — genuinely inert, unlike
// the old 50% default which was actually inside the emergency band
// (<=60 lowland, <=70 highland) and auto-triggered on boot.
float temps[NUM_SENSOR_SETS]       = {25.0f, 25.0f, 25.0f};
float hums[NUM_SENSOR_SETS]        = {60.0f, 60.0f, 60.0f};
float moistures[NUM_SENSOR_SETS]   = {77.0f, 77.0f, 77.0f};
bool  validSensor[NUM_SENSOR_SETS] = {true, true, true};   // DHT22
bool  soilOk[NUM_SENSOR_SETS]      = {true, true, true};
float soilRawMean[NUM_SENSOR_SETS] = {0, 0, 0};
float soilVwc[NUM_SENSOR_SETS]     = {0, 0, 0};
const int SOIL_PINS[NUM_SENSOR_SETS] = { SOIL_PIN_1, SOIL_PIN_2, SOIL_PIN_3 };

void buildZoneReadings();  // defined below; used by handleSimSerial()/setup()

// ─── Helpers ────────────────────────────────────────────────────────────────
void printSoil(int i) {
  if (soilOk[i])
    Serial.printf("SOIL-%d  gpio=%d raw=%.0f vwc=%.2f moist=%.1f\n",
                  i + 1, SOIL_PINS[i], soilRawMean[i], soilVwc[i], moistures[i]);
  else
    Serial.printf("SOIL_ERR sensor-%d  gpio=%d raw=%.0f\n", i + 1, SOIL_PINS[i], soilRawMean[i]);
}

// A bad raw value keeps the old moisture; soilOk says not to use it.
void setSoil(int i, float rawMean) {
  SoilReading r  = soilConvert(SOIL_PINS[i], rawMean);
  soilRawMean[i] = rawMean;
  soilOk[i]      = r.ok;
  if (r.ok) { soilVwc[i] = r.vwc; moistures[i] = r.moisture; }
}

float readSoilRaw(int pin) {
  uint32_t sum = 0;
  for (int s = 0; s < SOIL_SAMPLES; s++) sum += analogRead(pin);
  return (float)sum / SOIL_SAMPLES;
}

SensorSet sensorSet(int i) {
  return { temps[i], hums[i], moistures[i], validSensor[i], soilOk[i] };
}

// Read both tanks, then publish the lock state the pumps use.
void readReservoirs() {
  waterRes.lowPct = reservoirLowCfg.value().water;
  fertRes.lowPct  = reservoirLowCfg.value().fertilizer;
  waterRes.read();
  fertRes.read();
  waterReservoirSafe      = waterRes.safe;
  fertilizerReservoirSafe = fertRes.safe;
}

void readSensors() {
#if SIMULATE_SENSORS
  // Values live in temps[]/hums[]/moistures[]/validSensor[]/soilOk[] already —
  // they're written directly by handleSimSerial() from Serial commands.
  // Nothing to do here except echo current state each cycle.
  for (int i = 0; i < NUM_SENSOR_SETS; i++) {
    if (!validSensor[i]) {
      Serial.printf("DHT_ERR sensor-%d (simulated)\n", i + 1);
    } else {
      Serial.printf("SENSOR-%d  temp=%.1f  hum=%.1f (simulated)\n", i + 1, temps[i], hums[i]);
    }
    printSoil(i);
  }
#else
  DHT* dhts[NUM_SENSOR_SETS] = { &dht1, &dht2, &dht3 };

  // Soil and DHT22 are read independently: one failing does not hide the other.
  for (int i = 0; i < NUM_SENSOR_SETS; i++) {
    setSoil(i, readSoilRaw(SOIL_PINS[i]));
    printSoil(i);

    float t = dhts[i]->readTemperature();
    float h = dhts[i]->readHumidity();

    if (isnan(t) || isnan(h)) {
      validSensor[i] = false;
      Serial.printf("DHT_ERR sensor-%d\n", i + 1);
      continue;
    }
    float rawH     = h;
    h              = correctHumidity(i, h);   // once, here only
    temps[i]       = t;
    hums[i]        = h;
    validSensor[i] = true;
    Serial.printf("SENSOR-%d  temp=%.1f  hum=%.1f  raw=%.1f\n", i + 1, t, h, rawH);
  }
#endif
}

#if SIMULATE_SENSORS
// ─── Serial simulation command parser ──────────────────────────────────────
// Commands (one per line, Serial Monitor line-ending = Newline):
//   L <temp> <hum> <soilRaw>   -> sets lowland sensors 1 & 2 (identical)
//   H <temp> <hum> <soilRaw>   -> sets highland sensor 3
//   FAIL <1|2|3>               -> marks that sensor invalid (disconnect sim)
//   OVR L <0|1>                -> force lowland manual override
//   OVR H <0|1>                -> force highland manual override
//   OVR F <0|1>                -> force fertilizer pump manual override
//   OVR M <0|1>                -> force misting pump manual override
//   WATER <0|1>                -> force water reservoir safe (1) or low (0); ignores the water sensor
//   LEVEL <W|F> <percent>      -> feed a tank level (no pings); negative = failed read
//   MIST <tempOn> <humidityOn> -> set misting thresholds (same as config/misting)
//   RESET L                    -> clears lowland mechanical lock/cap history
//   RESET H                    -> clears highland mechanical lock/cap history
void applySimReading(int idx, float t, float h, int soilRaw) {
  temps[idx]       = t;
  hums[idx]        = h;
  setSoil(idx, soilRaw);        // each pin's own curve
  validSensor[idx] = true;
}

void handleSimSerial() {
  if (!Serial.available()) return;
  String line = Serial.readStringUntil('\n');
  line.trim();
  if (line.length() == 0) return;

  // Tokenize on spaces (no String.split in Arduino core; do it manually).
  const int MAX_TOK = 5;
  String tok[MAX_TOK];
  int nTok = 0;
  int start = 0;
  for (int i = 0; i <= line.length() && nTok < MAX_TOK; i++) {
    if (i == line.length() || line[i] == ' ') {
      if (i > start) tok[nTok++] = line.substring(start, i);
      start = i + 1;
    }
  }
  if (nTok == 0) return;
  tok[0].toUpperCase();

  if ((tok[0] == "L" || tok[0] == "H") && nTok >= 4) {
    float t       = tok[1].toFloat();
    float h       = tok[2].toFloat();
    int   soilRaw = tok[3].toInt();
    if (tok[0] == "L") {
      applySimReading(0, t, h, soilRaw);
      applySimReading(1, t, h, soilRaw);
      Serial.printf("SIM: lowland set  temp=%.1f hum=%.1f soilRaw=%d (moist=%.1f%%)\n",
                    t, h, soilRaw, moistures[0]);
    } else {
      applySimReading(2, t, h, soilRaw);
      Serial.printf("SIM: highland set  temp=%.1f hum=%.1f soilRaw=%d (moist=%.1f%%)\n",
                    t, h, soilRaw, moistures[2]);
    }
    buildZoneReadings();
  } else if (tok[0] == "FAIL" && nTok >= 2) {
    int idx = tok[1].toInt() - 1;
    if (idx >= 0 && idx < NUM_SENSOR_SETS) {
      validSensor[idx] = false;
      Serial.printf("SIM: sensor-%d marked invalid\n", idx + 1);
      buildZoneReadings();
    }
  } else if (tok[0] == "OVR" && nTok >= 3) {
    tok[1].toUpperCase();
    bool val = tok[2].toInt() != 0;
    if (tok[1] == "L") {
      manual.force(R_LOWLAND, val, millis());
      Serial.printf("SIM: lowland override = %s\n", val ? "TRUE" : "FALSE");
    } else if (tok[1] == "H") {
      manual.force(R_HIGHLAND, val, millis());
      Serial.printf("SIM: highland override = %s\n", val ? "TRUE" : "FALSE");
    } else if (tok[1] == "F") {
      manual.force(R_FERT, val, millis());
      Serial.printf("SIM: fertilizer override = %s\n", val ? "TRUE" : "FALSE");
    } else if (tok[1] == "M") {
      manual.force(R_MIST, val, millis());
      Serial.printf("SIM: misting override = %s\n", val ? "TRUE" : "FALSE");
    } else {
      Serial.println("SIM: OVR target must be L, H, F or M");
    }
  } else if (tok[0] == "MIST" && nTok >= 3) {
    mistingCtrl.setConfig(MistConfig{ tok[1].toFloat(), tok[2].toFloat() });
    Serial.printf("SIM: misting tempOn=%.1f humidityOn=%.1f\n",
                  mistingCtrl.config().tempOn, mistingCtrl.config().humidityOn);
  } else if (tok[0] == "LEVEL" && nTok >= 3) {
    tok[1].toUpperCase();
    Reservoir* r = (tok[1] == "W") ? &waterRes : ((tok[1] == "F") ? &fertRes : nullptr);
    if (r) {
      r->useSim = true; r->forced = false; r->simPct = tok[2].toFloat();
      Serial.printf("SIM: %s level = %.1f%%\n", r->name, r->simPct);
    } else {
      Serial.println("SIM: LEVEL target must be W or F");
    }
  } else if (tok[0] == "WATER" && nTok >= 2) {
    waterRes.force(tok[1].toInt() != 0);
    waterReservoirSafe = waterRes.safe;
    Serial.printf("SIM: water reservoir = %s\n", waterReservoirSafe ? "SAFE" : "LOW");
  } else if (tok[0] == "RESET" && nTok >= 2) {
    tok[1].toUpperCase();
    if (tok[1] == "L") {
      lowlandCheck.clear(); lowlandCheck.f.save("low");
      lowlandRest = ZoneRest{};
      Serial.println("SIM: lowland irrigation lock cleared");
    } else if (tok[1] == "H") {
      highlandCheck.clear(); highlandCheck.f.save("high");
      highlandRest = ZoneRest{};
      Serial.println("SIM: highland irrigation lock cleared");
    }
  } else {
    Serial.println("SIM: unrecognized command. Use: L/H <temp> <hum> <soilRaw> | FAIL <1-3> | OVR L/H/F/M <0|1> | WATER <0|1> | LEVEL W/F <pct> | MIST <tempOn> <humidityOn> | RESET L/H");
  }
}
#endif

// ⚠️ ASSUMPTION — sensor 1 + sensor 2 = lowland compartment (averaged,
// matches "2 soil + 2 DHT22 averaged" from the design memory), sensor 3 =
// highland compartment (standalone). Verify against your actual wiring —
// this mapping isn't stated in the irrigation doc itself.
void buildZoneReadings() {
  const SensorSet lowland[2]  = { sensorSet(0), sensorSet(1) };
  const SensorSet highland[1] = { sensorSet(2) };
  lowlandReading  = zoneFrom(lowlandReading,  lowland,  2);
  highlandReading = zoneFrom(highlandReading, highland, 1);
}

// One sample per sensor read.
void sampleChecks() {
  lowlandCheck.sample(lowlandReading.moisture,   lowlandReading.valid  && lowlandReading.soilValid);
  highlandCheck.sample(highlandReading.moisture, highlandReading.valid && highlandReading.soilValid);
  mistCheck.sample(highlandReading.humidity, highlandReading.temperature, highlandReading.valid);
}

void checkZone(ZoneCheck& chk, const char* key, IrrigationCause cause, const ZoneState& st,
               const ZoneReading& r, const ZoneThresholds& t, const ZoneRest& rest) {
  if (chk.update(cause, r.moisture, t.smStop, r.valid && r.soilValid, waterReservoirSafe,
                 st.manualOverride, rest.ms == 0, epochSeconds())) {
    chk.f.save(key);
    Serial.printf("CHECK %s  emergency=%d normal=%d%s\n", key, chk.f.failA, chk.f.failB,
                  chk.f.locked ? "  LOCKED" : "");
  }
}

#if !SIMULATE_SENSORS
// Clear fault flags, then status/faults. At most one write per call.
void serviceFaults() {
  struct Item { const char* flag; const char* status; const char* key; FaultState* f; };
  Item items[3] = {
    { "clear_fault_lowland",  "status/faults/lowland",  "low",  &lowlandCheck.f },
    { "clear_fault_highland", "status/faults/highland", "high", &highlandCheck.f },
    { "clear_fault_mist",     "status/faults/misting",  "mist", &mistCheck.f },
  };
  if (manual.controlNew) {
    for (int i = 0; i < 3; i++) {
      if (!JsonField::asBool(manual.control, items[i].flag, false)) continue;
      if (i == 0) lowlandCheck.clear(); else if (i == 1) highlandCheck.clear(); else mistCheck.clear();
      items[i].f->save(items[i].key);
      Serial.printf("CHECK %s cleared from the dashboard\n", items[i].key);
      char path[40];
      snprintf(path, sizeof(path), "control/%s", items[i].flag);
      rtdb.put(path, "false");   // if this fails the flag is read and cleared again
      manual.controlNew = false;
      return;
    }
    manual.controlNew = false;
  }
  static unsigned long lastTry = 0;
  if (millis() - lastTry < 2000UL) return;
  for (int i = 0; i < 3; i++) {
    if (!items[i].f->dirty) continue;
    lastTry = millis();
    char body[80];
    items[i].f->json(body, sizeof(body));
    if (rtdb.put(items[i].status, body)) items[i].f->dirty = false;
    return;
  }
}
#endif

// ─── updateIrrigation() — the finalized call site from the design doc ──────
void updateIrrigation() {
  // A manual run is on while the unit's own timer for it is running (manual_run.h).
  // evaluateZone() clears manualOverride when the cap, a lock or a low tank ends the
  // run; the sync below records that, so the run is not restarted next tick and
  // control/relay_X is written back to false.
  lowlandState.manualOverride  = manual.run[R_LOWLAND].active;
  highlandState.manualOverride = manual.run[R_HIGHLAND].active;

  float lowlandVpd  = computeVPD(lowlandReading.temperature,  lowlandReading.humidity);
  float highlandVpd = computeVPD(highlandReading.temperature, highlandReading.humidity);

  lowlandCapHistory.mechanicalLock  = lowlandCheck.f.locked;
  highlandCapHistory.mechanicalLock = highlandCheck.f.locked;

  evaluateZone(lowlandState,  lowlandReading,  lowlandThreshCfg.value(),  lowlandVpd,
               lowlandCause,  lowlandBudget,  WATER_LIMIT_LOWLAND,
               lowlandCapHistory,  lowlandRest, waterReservoirSafe,
               pumpShare.freeFor(lowlandState.finalActive, highlandState.finalActive));
  evaluateZone(highlandState, highlandReading, highlandThreshCfg.value(), highlandVpd,
               highlandCause, highlandBudget, WATER_LIMIT_HIGHLAND,
               highlandCapHistory, highlandRest, waterReservoirSafe,
               pumpShare.freeFor(highlandState.finalActive, lowlandState.finalActive));   // lowland is already updated

  checkZone(lowlandCheck,  "low",  lowlandCause,  lowlandState,  lowlandReading,  lowlandThreshCfg.value(),  lowlandRest);
  checkZone(highlandCheck, "high", highlandCause, highlandState, highlandReading, highlandThreshCfg.value(), highlandRest);

  manual.sync(R_LOWLAND,  lowlandState.manualOverride);
  manual.sync(R_HIGHLAND, highlandState.manualOverride);

  logIfChanged(lowlandCapHistory.mechanicalLock,  lastLoggedLowlandFault,  "LOWLAND_FAULT");
  logIfChanged(highlandCapHistory.mechanicalLock, lastLoggedHighlandFault, "HIGHLAND_FAULT");

  // The only pin writes for irrigation. Each Load cuts its run at 30 s.
  bool lowlandOut  = loadLowland.drive(lowlandState.finalActive);
  bool highlandOut = loadHighland.drive(highlandState.finalActive);
  bool pumpOut     = loadWaterPump.drive(lowlandOut || highlandOut);
  pumpShare.note(pumpOut);
  if (loadLowland.takeTrip())   Serial.println("LOWLAND_VALVE CUT at the 30 s limit");
  if (loadHighland.takeTrip())  Serial.println("HIGHLAND_VALVE CUT at the 30 s limit");
  if (loadWaterPump.takeTrip()) Serial.println("WATER_PUMP CUT at the 30 s limit");

  logIfChanged(lowlandOut,  lastLoggedLowland,  "LOWLAND");
  logIfChanged(highlandOut, lastLoggedHighland, "HIGHLAND");
  logIfChanged(pumpOut,     lastLoggedPump,     "PUMP");
}

// ═════════════════════════════════════════════════════════════════════════
void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("\n=== Guarden booting ===");
  lowlandCheck.f.load("low");      // locks survive a reboot
  highlandCheck.f.load("high");
  mistCheck.f.load("mist");

  loadWaterPump.begin();   // all outputs off on boot
  loadLowland.begin();
  loadHighland.begin();

  pumpFertilizer.begin();
  pumpMist.begin();

  analogReadResolution(12);                  // soil.h curves assume 12-bit, 11 dB
  for (int i = 0; i < NUM_SENSOR_SETS; i++) analogSetPinAttenuation(SOIL_PINS[i], ADC_11db);

  waterRes.begin();
  fertRes.begin();
#if !RES_SENSORS_CONNECTED
  waterRes.useSim = true; waterRes.simPct = 100.0f;
  fertRes.useSim  = true; fertRes.simPct  = 100.0f;
  Serial.println("RES: sensors not connected (simulation build) - tanks simulated full. Set RES_SENSORS_CONNECTED 1 to use the JSN.");
#endif
  readReservoirs();   // first read at boot, so a low tank locks at once

  dht1.begin(); dht2.begin(); dht3.begin();

  Serial.println("Waiting for DHT22 sensors to settle...");
  delay(3500);

  Serial.println("Initial sensor read...");
  readSensors();
  buildZoneReadings();
  sampleChecks();

  uploaderBegin();

  Serial.print("WiFi connecting");
  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000UL) {
    delay(500); Serial.print('.');
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("WiFi connected");

    // Find our system (e.g. "unit-1") — every RTDB path below lives under
    // systems/<systemId>/. If this fails, readings are buffered and loop() retries.
    if (rtdb.resolveSystemId(DEVICE_ACCESS_CODE)) {
      Serial.printf("SYSTEM_ID: %s\n", rtdb.systemId());
    } else {
      Serial.println("SYSTEM_ID: lookup failed — buffering readings, will retry");
    }

    firebaseInitNTP();
    waitForNTP(10000UL);

    fertScheduleCfg.forceFetch();
    lowlandThreshCfg.forceFetch();
    highlandThreshCfg.forceFetch();
    mistCfg.forceFetch();
    reservoirLowCfg.forceFetch();
    mistingCtrl.setConfig(mistCfg.value());

    Serial.printf("BOOT FERT SCHEDULE  %02d:%02d, %d s (0 = old end-time schedule)\n",
                  fertScheduleCfg.value().startHour, fertScheduleCfg.value().startMinute,
                  fertScheduleCfg.value().durationSec);
  } else {
    Serial.println("WiFi timeout — using default fert schedule, NTP unavailable");
  }

  lastSensorRead          = millis();
  lastUpload              = millis();
  lastReservoirRead       = millis();
}

// ═════════════════════════════════════════════════════════════════════════
void loop() {
#if SIMULATE_SENSORS
  // 0. Check for a simulation command every loop (~100ms latency, fine for typing).
  handleSimSerial();
#endif

  // 0b. If WiFi failed at boot, request NTP once it's connected — without a
  // valid clock the fertilizer schedule can never fire.
  if (WiFi.status() == WL_CONNECTED) firebaseInitNTP();  // no-op after first call

  // 0c. System ID still unknown (lookup failed at boot, or WiFi came up late):
  // retry every CONFIG_POLL_INTERVAL. Config polls and uploads start working
  // on their own once it resolves; until then readings are buffered.
  static unsigned long lastIdLookup = 0;
  if (!rtdb.hasSystemId() && WiFi.status() == WL_CONNECTED &&
      millis() - lastIdLookup >= CONFIG_POLL_INTERVAL) {
    lastIdLookup = millis();
    if (rtdb.resolveSystemId(DEVICE_ACCESS_CODE)) {
      Serial.printf("SYSTEM_ID: %s\n", rtdb.systemId());
    }
  }

  // 1. Refresh polled fertilizer schedule (every 15s, only refetches when changed).
  fertScheduleCfg.poll();
  lowlandThreshCfg.poll();
  highlandThreshCfg.poll();
  reservoirLowCfg.poll();
  if (mistCfg.poll()) mistingCtrl.setConfig(mistCfg.value());

  // 2. Read sensors on interval (every 5s).
  if (millis() - lastSensorRead >= SENSOR_INTERVAL) {
    lastSensorRead = millis();
    readSensors();
    buildZoneReadings();
    sampleChecks();
  }

  // 2b. Read both tanks (every 5s) BEFORE irrigation, so the lock is current this pass.
  if (millis() - lastReservoirRead >= SENSOR_INTERVAL) {
    lastReservoirRead = millis();
    readReservoirs();
  }

  // 3. End any manual run whose own timer is up, BEFORE the outputs are driven.
  //    (The dashboard is polled at the end of the pass, after the pins are set.)
  manual.tick(millis());

  // 4. Drive irrigation (dual-zone, finalized logic) every loop, ~100ms.
  updateIrrigation();

  // 5. Drive the fertilizer pump every loop, ~100ms.
  // Interlock: a mechanical lock on either zone means water delivery is
  // suspect, so fertilizer is blocked too — including manual override,
  // mirroring evaluateZone()'s "lock blocks manual" rule.
  // A low fertilizer tank locks the fertilizer pump too; a low WATER tank does not.
  bool fertLocked = lowlandCapHistory.mechanicalLock || highlandCapHistory.mechanicalLock || !fertilizerReservoirSafe;
  static bool lastLoggedFertLock = false;
  logIfChanged(fertLocked, lastLoggedFertLock, "FERT_LOCKOUT");

  pumpFertilizer.overrideActive = manual.run[R_FERT].active;
  pumpMist.overrideActive       = manual.run[R_MIST].active;

  time_t now; time(&now);
  bool fertAuto = decideFertilizer(fertScheduleCfg.value(), now) && !fertLocked;
  if (fertLocked) pumpFertilizer.overrideActive = false;
  // Time left in each kind of run, for the pump's own cut-off timer.
  unsigned long schedLeftMs = fertScheduleLeftMs(fertScheduleCfg.value(), now);
  unsigned long manualLeftMs = 0;
  if (manual.run[R_FERT].active) {
    unsigned long ran = millis() - manual.run[R_FERT].startMs;
    manualLeftMs = ran < manual.run[R_FERT].durMs ? manual.run[R_FERT].durMs - ran : 1;
  }
  pumpFertilizer.update(fertAuto, schedLeftMs, manualLeftMs);

  // 5b. Drive the misting pump every loop (highland sensor, water-safe lock).
  mistingCtrl.update(pumpMist, highlandReading, waterReservoirSafe, mistCheck.f.locked);
  if (mistCheck.update(mistingCtrl.autoRunning(),
                       highlandReading.humidity    <= mistingCtrl.config().humidityOn,
                       highlandReading.temperature >= mistingCtrl.config().tempOn,
                       highlandReading.valid, waterReservoirSafe, pumpMist.overrideActive,
                       mistingCtrl.restOver(), epochSeconds())) {
    mistCheck.f.save("mist");
    Serial.printf("CHECK mist  failures=%d%s\n", mistCheck.f.failA, mistCheck.f.locked ? "  LOCKED" : "");
  }
  manual.sync(R_FERT, pumpFertilizer.overrideActive);   // a lock or low tank ended the run
  manual.sync(R_MIST, pumpMist.overrideActive);

  // 5c. Dashboard commands: one GET of `control`, then write relay_X back to false
  //     for runs that ended. Last on purpose: every pin is already set for this pass.
#if !SIMULATE_SENSORS
  {
    bool blocked[R_COUNT] = {
      !waterReservoirSafe || lowlandCapHistory.mechanicalLock  || !lowlandReading.valid  || !lowlandReading.soilValid
        || !pumpShare.freeFor(lowlandState.finalActive, highlandState.finalActive),
      !waterReservoirSafe || highlandCapHistory.mechanicalLock || !highlandReading.valid || !highlandReading.soilValid
        || !pumpShare.freeFor(highlandState.finalActive, lowlandState.finalActive),
      fertLocked,
      !waterReservoirSafe || mistCheck.f.locked
    };
    manual.service(rtdb, millis(), firebaseEpochMs(), blocked);
    serviceFaults();
  }
#endif

  // 6. Push to Firebase (every 10s).
  if (millis() - lastUpload >= UPLOAD_INTERVAL) {
    lastUpload = millis();

    bool anyValid = validSensor[0] || validSensor[1] || validSensor[2];
    if (!anyValid) {
      Serial.println("UPLOAD_SKIP: no valid sensor readings this cycle");
    } else {
      // Average only over currently-valid sensors — a FAIL'd sensor's last
      // known temps[]/hums[]/moistures[] value is stale and must not be
      // blended into the uploaded average just because the array slot
      // still holds an old number. validSensor[] is the source of truth,
      // not "does the array have something in it."
      float sumTemp = 0, sumHum = 0;
      int   validCount = 0;
      SensorSet sets[NUM_SENSOR_SETS];
      bool  complete[NUM_SENSOR_SETS];   // only a fully good set writes sensors/*
      for (int i = 0; i < NUM_SENSOR_SETS; i++) {
        sets[i]     = sensorSet(i);
        complete[i] = validSensor[i] && soilOk[i];
        if (!validSensor[i]) continue;
        sumTemp += temps[i];
        sumHum  += hums[i];
        validCount++;
      }
      float avgTemp     = sumTemp / validCount;
      float avgHum      = sumHum  / validCount;
      float avgMoisture = soilAverage(sets, NUM_SENSOR_SETS);   // NAN = none good

      Serial.printf("AVG  temp=%.1f  hum=%.1f  moisture=%.1f  (DHT from %d/%d sensors)\n",
                    avgTemp, avgHum, avgMoisture, validCount, NUM_SENSOR_SETS);

      uploadOrBuffer(rtdb, avgTemp, avgHum, avgMoisture, temps, hums, moistures, complete);
    }
  }

  // 6b. Dashboard level + low notification (at most one HTTP request per pass).
  reservoirService(rtdb, waterRes, fertRes);

  delay(100);
}