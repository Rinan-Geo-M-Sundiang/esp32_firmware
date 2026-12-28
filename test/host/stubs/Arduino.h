// Minimal Arduino stand-in for PC tests only.
#pragma once
#include <string>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <sys/time.h>
struct String {
  std::string s;
  String() {}
  String(const char* c) : s(c) {}
  String(const std::string& c) : s(c) {}
  int length() const { return (int)s.size(); }
  const char* c_str() const { return s.c_str(); }
  char operator[](int i) const { return s[i]; }
  String& operator+=(const char* c) { s += c; return *this; }
  bool operator==(const char* c) const { return s == c; }
  bool isEmpty() const { return s.empty(); }
  int indexOf(const String& x, int from = 0) const { size_t p = s.find(x.s, from); return p == std::string::npos ? -1 : (int)p; }
  String substring(int a, int b) const { return String(s.substr(a, b - a)); }
  void trim() { size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n"); s = a == std::string::npos ? "" : s.substr(a, b - a + 1); }
  long toInt() const { return atol(s.c_str()); }
};
struct SerialStub { template<class... A> void printf(A...) {} template<class T> void println(T) {} template<class T> void print(T) {} };
static SerialStub Serial;
extern unsigned long fakeMs;
inline unsigned long millis() { return fakeMs; }
inline void delay(unsigned long ms) { fakeMs += ms; }
#define F(x) x
#define LOW 0
#define HIGH 1
#define OUTPUT 1
inline void pinMode(int, int) {}
inline void digitalWrite(int, int) {}
#define constrain(x,l,h) ((x)<(l)?(l):((x)>(h)?(h):(x)))
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m) (void)(m)
#define portEXIT_CRITICAL(m) (void)(m)
inline void configTime(long, long, const char*) {}
