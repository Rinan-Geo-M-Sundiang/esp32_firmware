// rtdb_client.h — the ONE place that talks HTTP to Firebase RTDB.
//
// Before: seven functions (three pushers, four fetchers) each rebuilt a
// WiFiClientSecure, formatted the same "<db>/<path>.json?auth=<secret>" URL,
// and repeated identical http.begin/GET-or-PUT/end + status handling.
// Now every call site is one line: client.get(path, out) / client.put(path, body).
//
// Database layout: everything the device reads or writes lives under
// "systems/<systemId>/". The systemId is not hardcoded — it is looked up once
// from "deviceAccessCodes/<accessCode>/systemId" (resolveSystemId()). Call
// sites keep using short paths ("config/misting", "sensors/highland"); this
// class adds the "systems/<systemId>/" prefix. Until the systemId is known,
// get()/put() refuse to run (return false) instead of touching the wrong node.
#pragma once
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>

#define RTDB_MAX_SYSTEM_ID_LEN 32
#define RTDB_TIMEOUT_MS        3000   // per request; load.h cuts pumps at 30 s regardless

class RtdbClient {
public:
  RtdbClient(const char* dbUrl, const char* secret)
    : _dbUrl(dbUrl), _secret(secret) { _systemId[0] = '\0'; }

  // ── System ID ────────────────────────────────────────────────────────────
  // GET deviceAccessCodes/<accessCode>/systemId and remember it.
  // Returns false (and stays "not ready") on no-WiFi, HTTP error, a missing
  // code ("null"), or an ID that is not a safe single path segment.
  bool resolveSystemId(const char* accessCode) {
    char path[64];
    int n = snprintf(path, sizeof(path), "deviceAccessCodes/%s/systemId", accessCode);
    if (n <= 0 || n >= (int)sizeof(path)) return false;

    String payload;
    if (!_getAt(path, payload)) return false;
    return _acceptSystemIdJson(payload);
  }

  bool        hasSystemId() const { return _systemId[0] != '\0'; }
  const char* systemId()    const { return _systemId; }

  // ── Scoped access: path is relative to systems/<systemId>/ ──────────────
  // GET /systems/<systemId>/<path>.json — fills `out` with the raw response body.
  // Returns false on no systemId, no-WiFi, connect failure, or non-200.
  bool get(const char* path, String& out) {
    char full[160];
    if (!_scopedPath(path, full, sizeof(full))) { _lastGetOk = false; return false; }
    _lastGetOk = _getAt(full, out);
    return _lastGetOk;
  }

  // Did the most recent get() succeed? PolledConfig uses it to tell a failed
  // fetch (retry) from a value that was fetched but rejected (keep last good).
  bool lastGetOk() const { return _lastGetOk; }

  // PUT /systems/<systemId>/<path>.json with a raw JSON body (object, number, or quoted string).
  bool put(const char* path, const char* jsonBody) {
    char full[160];
    if (!_scopedPath(path, full, sizeof(full))) return false;
    return _putAt(full, jsonBody);
  }

  // PATCH: updates only the fields in jsonBody; the node's other fields stay.
  bool patch(const char* path, const char* jsonBody) {
    char full[160];
    if (!_scopedPath(path, full, sizeof(full))) return false;
    return _putAt(full, jsonBody, "PATCH");
  }

  // Convenience for the common "write one number" case (averages).
  bool putFloat(const char* path, float value) {
    char body[32];
    snprintf(body, sizeof(body), "%.2f", value);
    return put(path, body);
  }

  // Convenience for reading a boolean flag path (e.g. control/relay).
  bool getBool(const char* path, bool defaultVal = false) {
    String payload;
    if (!get(path, payload)) return defaultVal;
    return payload == "true";
  }

  // Convenience for reading a "*_updated" epoch-seconds timestamp path.
  // Returns 0 on failure or unset — callers treat 0 as "no signal yet".
  unsigned long getTimestamp(const char* path) {
    String payload;
    if (!get(path, payload)) return 0;
    return strtoul(payload.c_str(), nullptr, 10);
  }

private:
  const char* _dbUrl;
  const char* _secret;
  char        _systemId[RTDB_MAX_SYSTEM_ID_LEN + 1];
  bool        _lastGetOk = false;

  // "systems/<systemId>/<path>" — false if the systemId is unknown or it does not fit.
  bool _scopedPath(const char* path, char* out, size_t outSize) const {
    if (!hasSystemId()) return false;
    int n = snprintf(out, outSize, "systems/%s/%s", _systemId, path);
    return n > 0 && n < (int)outSize;
  }

  // Accepts only a JSON string like "unit-1": 1..32 chars of [A-Za-z0-9_-].
  // Rejects null, numbers, objects, and anything containing '/', '.', etc.,
  // so a bad database value can never redirect reads/writes to another node.
  bool _acceptSystemIdJson(const String& payload) {
    String p = payload;
    p.trim();
    int len = (int)p.length();
    if (len < 3 || p[0] != '"' || p[len - 1] != '"') {
      Serial.println("RTDB_ERR systemId missing or not a string");
      return false;
    }
    int idLen = len - 2;
    if (idLen > RTDB_MAX_SYSTEM_ID_LEN) {
      Serial.println("RTDB_ERR systemId too long");
      return false;
    }
    for (int i = 1; i <= idLen; i++) {
      char c = p[i];
      bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '-' || c == '_';
      if (!ok) {
        Serial.println("RTDB_ERR systemId has unsafe characters");
        return false;
      }
    }
    for (int i = 0; i < idLen; i++) _systemId[i] = p[i + 1];
    _systemId[idLen] = '\0';
    return true;
  }

  // "<db>/<fullPath>.json?auth=<secret>" — false if it does not fit.
  bool _url(const char* fullPath, char* out, size_t outSize) const {
    int n = snprintf(out, outSize, "%s/%s.json?auth=%s", _dbUrl, fullPath, _secret);
    return n > 0 && n < (int)outSize;
  }

  // GET at an absolute RTDB path (no systems/<id>/ prefix added).
  bool _getAt(const char* fullPath, String& out) {
    if (WiFi.status() != WL_CONNECTED) return false;

    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;

    char url[256];
    if (!_url(fullPath, url, sizeof(url))) {
      Serial.printf("RTDB_ERR url too long -> %s\n", fullPath);
      return false;
    }

    if (!http.begin(client, url)) {
      Serial.printf("RTDB_ERR begin -> %s\n", fullPath);
      return false;
    }
    http.setConnectTimeout(RTDB_TIMEOUT_MS);   // a dead link must not stall loop()
    http.setTimeout(RTDB_TIMEOUT_MS);

    int code = http.GET();
    out = http.getString();
    http.end();

    if (code != 200) {
      Serial.printf("RTDB_ERR GET %d -> %s\n", code, fullPath);
      return false;
    }
    return true;
  }

  // PUT at an absolute RTDB path (no systems/<id>/ prefix added).
  bool _putAt(const char* fullPath, const char* jsonBody, const char* method = "PUT") {
    if (WiFi.status() != WL_CONNECTED) return false;

    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;

    char url[256];
    if (!_url(fullPath, url, sizeof(url))) {
      Serial.printf("RTDB_ERR url too long -> %s\n", fullPath);
      return false;
    }

    if (!http.begin(client, url)) {
      Serial.printf("RTDB_ERR begin -> %s\n", fullPath);
      return false;
    }
    http.setConnectTimeout(RTDB_TIMEOUT_MS);   // a dead link must not stall loop()
    http.setTimeout(RTDB_TIMEOUT_MS);

    http.addHeader(F("Content-Type"), F("application/json"));
    int code = http.sendRequest(method, (uint8_t*)jsonBody, strlen(jsonBody));
    http.end();

    if (code < 200 || code > 299) {
      Serial.printf("RTDB_ERR %s %d -> %s\n", method, code, fullPath);
      return false;
    }
    return true;
  }
};