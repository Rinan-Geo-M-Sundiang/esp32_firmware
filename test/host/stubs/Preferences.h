#pragma once
#include <Arduino.h>
#include <map>
struct Preferences {
  static std::map<std::string, std::string>& s() { static std::map<std::string, std::string> m; return m; }
  static std::map<std::string, int>& i() { static std::map<std::string, int> m; return m; }
  bool begin(const char*, bool) { return true; } void end() {}
  int getInt(const char* k, int d) { return i().count(k) ? i()[k] : d; }
  void putInt(const char* k, int v) { i()[k] = v; }
  String getString(const char* k, const char* d) { return s().count(k) ? String(s()[k]) : String(d); }
  void putString(const char* k, const char* v) { s()[k] = v; }
  void remove(const char* k) { s().erase(k); }
};
