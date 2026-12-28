// Records every PUT so tests can check what would be written.
#pragma once
#include <Arduino.h>
#include <vector>
#include <utility>
#include <WiFiClientSecure.h>
extern std::vector<std::pair<std::string, std::string>> puts_;
struct HTTPClient {
  std::string url;
  bool begin(WiFiClientSecure&, const char* u) { url = u; return true; }
  void setConnectTimeout(int) {} void setTimeout(int) {} void addHeader(const char*, const char*) {} void end() {}
  int GET() { return 200; }
  String getString() { return String("\"unit-1\""); }
  int PUT(uint8_t* b, size_t n) { puts_.push_back({url, std::string((char*)b, n)}); return 200; }
};
