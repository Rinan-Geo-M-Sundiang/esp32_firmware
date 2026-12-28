// firebase_uploader.h — NTP, offline buffering, and zone-sensor/averages
// upload. HTTP mechanics now live in rtdb_client.h; this file only builds
// the JSON bodies and decides when to buffer vs. push.
#pragma once

#include <WiFi.h>
#include "rtdb_client.h"
#include "offline_buffer.h"
#include "vpd.h"

// ─── WiFi ───────────────────────────────────────────────────────────────────
#define WIFI_SSID    "HUAWEI-2.4G-7Sj5"
#define WIFI_PASS    "n2Abeu7Q"

// ─── Firebase RTDB ──────────────────────────────────────────────────────────
#define FIREBASE_DB_URL "https://esp32testing-477e7-default-rtdb.asia-southeast1.firebasedatabase.app"
#define FIREBASE_SECRET "43yYixk5sz0ssIFjCFzVsvHaMdaKPyBX6UIko1ye"

// The device finds its system by reading deviceAccessCodes/<code>/systemId
// (e.g. "unit-1"); every other path then lives under systems/<systemId>/.
#define DEVICE_ACCESS_CODE "ET7F3K2Q"

// ─── NTP ────────────────────────────────────────────────────────────────────
#define NTP_SERVER     "pool.ntp.org"
#define NTP_GMT_OFFSET 28800L  // UTC+8 Philippines
#define NTP_DST_OFFSET 0L

#define NUM_ZONES 3

static OfflineBuffer _offBuf;
static bool          _ntpSynced = false;

inline void firebaseInitNTP() {
  if (_ntpSynced) return;
  configTime(NTP_GMT_OFFSET, NTP_DST_OFFSET, NTP_SERVER);
  _ntpSynced = true;
  Serial.println(F("NTP: sync requested"));
}

// Returns Unix epoch in SECONDS, or 0 if NTP hasn't synced yet.
inline unsigned long firebaseEpochSeconds() {
  time_t now;
  time(&now);
  return (now > 1000000000UL) ? (unsigned long)now : 0UL;
}

// Returns Unix epoch in MILLISECONDS, or 0 if NTP hasn't synced yet.
inline unsigned long long firebaseEpochMs() {
  struct timeval tv;
  gettimeofday(&tv, NULL);
  if (tv.tv_sec < 1000000000L) return 0ULL;
  return (unsigned long long)tv.tv_sec * 1000ULL + (unsigned long long)tv.tv_usec / 1000ULL;
}

inline bool waitForNTP(unsigned long timeoutMs = 10000UL) {
  Serial.print("NTP syncing");
  unsigned long t0 = millis();
  while (millis() - t0 < timeoutMs) {
    time_t now;
    time(&now);
    if (now > 1000000000UL) {
      Serial.printf(" OK  epoch=%lu\n", (unsigned long)now);
      return true;
    }
    delay(500);
    Serial.print('.');
  }
  Serial.println(" TIMEOUT — uploads will be skipped until sync");
  return false;
}

inline void uploaderBegin() {
  _offBuf.begin();
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.println(F("WIFI: connecting..."));
}

// Sensor set i (0-based, same order as temps[]/hums[]/moistures[] in main.ino)
// -> RTDB node under sensors/ and the crop it watches.
//   set 1 = lowland tomato, set 2 = lowland eggplant, set 3 = highland bell pepper.
static const char* const SENSOR_NODE[NUM_ZONES]  = { "lowland-t", "lowland-e", "highland" };
static const char* const SENSOR_PLANT[NUM_ZONES] = { "tomato",    "eggplant",  "bell_pepper" };

inline bool _pushZoneSensor(RtdbClient& client, int idx, float temp, float hum,
                             float moisture, unsigned long long tsMs) {
  moisture = constrain(moisture, 0.0f, 100.0f);

  char body[200];
  snprintf(body, sizeof(body),
           "{\"temperature\":%.2f,\"humidity\":%.2f,\"moisture\":%.2f,\"plant\":\"%s\",\"updatedAt\":%llu}",
           temp, hum, moisture, SENSOR_PLANT[idx], tsMs);

  char path[32];
  snprintf(path, sizeof(path), "sensors/%s", SENSOR_NODE[idx]);

  return client.put(path, body);
}

inline bool _pushAverages(RtdbClient& client, float avgTemp, float avgHum, float avgMoisture) {
  bool ok = true;
  if (!client.putFloat("averages/temperature", avgTemp)) ok = false;
  if (!client.putFloat("averages/humidity",    avgHum))  ok = false;
  // NAN = no good soil reading: leave the node alone, never write a made-up 0.
  if (!isnan(avgMoisture) && !client.putFloat("averages/moisture", avgMoisture)) ok = false;
  if (!client.putFloat("averages/vpd",         computeVPD(avgTemp, avgHum))) ok = false;
  return ok;
}

// Heartbeat: the dashboard can tell the ESP32 is alive (the Mini PC keeps
// its own status/miniPc/lastCycleAt). Epoch milliseconds, like the sensors.
inline bool _pushStatus(RtdbClient& client, unsigned long long tsMs) {
  char body[32];
  snprintf(body, sizeof(body), "%llu", tsMs);
  return client.put("status/esp32/lastCycleAt", body);
}

inline bool _pushAll(RtdbClient& client, float avgTemp, float avgHum, float avgMoisture,
                      float temps[NUM_ZONES], float hums[NUM_ZONES], float moistures[NUM_ZONES],
                      bool validZones[NUM_ZONES], unsigned long long tsMs) {
  bool ok = true;

  for (int i = 0; i < NUM_ZONES; i++) {
    if (!validZones[i]) {
      Serial.printf("ZONE_SKIP: %s (sensor error)\n", SENSOR_NODE[i]);
      continue;
    }
    if (!_pushZoneSensor(client, i, temps[i], hums[i], moistures[i], tsMs)) {
      Serial.printf("ZONE_ERR: %s\n", SENSOR_NODE[i]);
      ok = false;
    } else {
      Serial.printf("ZONE_OK %s: temp=%.2f hum=%.2f moist=%.2f\n",
                    SENSOR_NODE[i], temps[i], hums[i], moistures[i]);
    }
  }

  if (!_pushAverages(client, avgTemp, avgHum, avgMoisture)) {
    Serial.println(F("AVG_ERR: failed to write averages"));
    ok = false;
  } else {
    Serial.printf("AVG_OK: temp=%.2f hum=%.2f moisture=%.2f tsMs=%llu\n",
                  avgTemp, avgHum, avgMoisture, tsMs);
  }

  // Heartbeat only — a failed heartbeat does not re-buffer the readings.
  if (!_pushStatus(client, tsMs)) Serial.println(F("STATUS_ERR: failed to write status/esp32"));

  return ok;
}

inline void uploadOrBuffer(RtdbClient& client, float avgTemp, float avgHum, float avgMoisture,
                            float temps[NUM_ZONES], float hums[NUM_ZONES],
                            float moistures[NUM_ZONES], bool validZones[NUM_ZONES]) {
  // No WiFi, OR WiFi is up but the system ID (deviceAccessCodes lookup) is not
  // known yet: we cannot build a valid path, so keep the reading in flash.
  // main.ino retries the lookup; the buffer drains once it succeeds.
  if (WiFi.status() != WL_CONNECTED || !client.hasSystemId()) {
    _offBuf.push(avgTemp, avgHum, firebaseEpochSeconds());
    Serial.printf("OFFLINE: buffered (queue=%d)\n", _offBuf.count());
    return;
  }

  firebaseInitNTP();

  // Drain any readings buffered while offline.
  if (_offBuf.count() > 0) {
    Serial.printf("SYNC: draining %d buffered average(s)\n", _offBuf.count());
    Reading r;
    while (_offBuf.pop(r)) {
      if (!_pushAverages(client, r.temp, r.hum, NAN)) {   // buffer holds no moisture
        _offBuf.push(r.temp, r.hum, r.ts);
        Serial.println(F("SYNC: REST error, aborting drain"));
        break;
      }
      delay(60);
    }
  }

  unsigned long long tsMs = firebaseEpochMs();
  if (tsMs == 0ULL) {
    Serial.println(F("UPLOAD_SKIP: NTP not yet synced, skipping this cycle"));
    return;
  }

  if (_pushAll(client, avgTemp, avgHum, avgMoisture, temps, hums, moistures, validZones, tsMs)) {
    Serial.printf("UPLOAD_OK tsMs=%llu\n", tsMs);
  } else {
    _offBuf.push(avgTemp, avgHum, (unsigned long)(tsMs / 1000ULL));
    Serial.println(F("UPLOAD_FAIL: averages buffered"));
  }
}