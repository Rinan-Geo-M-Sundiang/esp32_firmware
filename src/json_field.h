// json_field.h — shared, pure JSON field extraction.
//
// Guarden's RTDB payloads are small flat objects, so a hand-rolled string
// scan is fine (no library, no heap churn) — but the scan itself must live
// in exactly one place. Previously fetchRemoteThresholds() and
// fetchFertSchedule() each carried their own copy of this exact logic;
// a parsing edge case fixed in one silently stayed broken in the other.
//
// Pure functions: string in, value out. No WiFi, no hardware — testable
// off-device.
#pragma once
#include <Arduino.h>
#include <stdlib.h>

namespace JsonField {

// Locates "key": <value> inside a flat JSON object and returns the raw
// (untyped) value substring, trimmed. Empty string if the key is missing
// or malformed.
inline String rawValue(const String& json, const char* key) {
  String searchKey = "\"";
  searchKey += key;
  searchKey += "\"";

  int pos = json.indexOf(searchKey);
  if (pos < 0) return String();

  pos = json.indexOf(":", pos);
  if (pos < 0) return String();
  pos++;

  while (pos < (int)json.length() && (json[pos] == ' ' || json[pos] == '\t')) pos++;

  int endPos = pos;
  while (endPos < (int)json.length() && json[endPos] != ',' && json[endPos] != '}') endPos++;

  String val = json.substring(pos, endPos);
  val.trim();
  return val;
}

// True only if the whole value is a number: quoted text, "12abc" and "-" are not.
inline bool toNumber(const String& raw, float& out) {
  if (raw.length() == 0) return false;
  if (!(raw[0] == '-' || raw[0] == '.' || (raw[0] >= '0' && raw[0] <= '9'))) return false;
  char* end = nullptr;
  float v = strtof(raw.c_str(), &end);
  if (end == raw.c_str() || *end != '\0') return false;
  out = v;
  return true;
}

inline float asFloat(const String& json, const char* key, float def) {
  float v;
  return toNumber(rawValue(json, key), v) ? v : def;
}

inline int asInt(const String& json, const char* key, int def) {
  float v;
  return toNumber(rawValue(json, key), v) ? (int)v : def;
}

// Setting check (core 3). A missing key leaves `value` as it is and passes.
// A present one must be a number from lo to hi, else `value` is kept and it fails.
inline bool readRange(const String& json, const char* key, float lo, float hi, float& value) {
  String raw = rawValue(json, key);
  if (raw.length() == 0) return true;
  float v;
  if (!toNumber(raw, v) || !(v >= lo && v <= hi)) return false;
  value = v;
  return true;
}

// Same, for whole numbers.
inline bool readWhole(const String& json, const char* key, int lo, int hi, int& value) {
  float v = value;
  if (!readRange(json, key, lo, hi, v) || v != (int)v) return false;
  value = (int)v;
  return true;
}

inline bool asBool(const String& json, const char* key, bool def) {
  String raw = rawValue(json, key);
  if (raw == "true")  return true;
  if (raw == "false") return false;
  return def;
}

} // namespace JsonField