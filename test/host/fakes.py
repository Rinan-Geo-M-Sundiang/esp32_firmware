"""Shared helper for test_branch*.py: fake ESP32 hardware + build and run with g++. Do not run this one."""
import os, shutil, subprocess, sys, tempfile

FAKES = {}
FAKES["Arduino.h"] = r'''// Tiny fake Arduino so the real firmware headers run on a PC.
#pragma once
#include <string>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
class String {
 public:
  std::string s;
  String() {}
  String(const char* c) : s(c) {}
  String(const std::string& c) : s(c) {}
  String& operator+=(const char* c) { s += c; return *this; }
  int indexOf(const String& k, int from = 0) const { auto p = s.find(k.s, from); return p == std::string::npos ? -1 : (int)p; }
  unsigned length() const { return (unsigned)s.size(); }
  char operator[](int i) const { return s[i]; }
  String substring(int a, int b) const { return String(s.substr(a, b - a)); }
  void trim() { auto a = s.find_first_not_of(" \t\r\n"); auto b = s.find_last_not_of(" \t\r\n"); s = a == std::string::npos ? "" : s.substr(a, b - a + 1); }
  const char* c_str() const { return s.c_str(); }
  bool operator==(const char* c) const { return s == c; }
};
inline unsigned long fakeMs = 1000;
inline unsigned long millis() { return fakeMs; }
struct FakeSerial { template <class... A> void printf(const char*, A...) {} void println(const char*) {} };
inline FakeSerial Serial;
#define HIGH 1
#define LOW 0
#define INPUT 0
#define OUTPUT 1
#define constrain(x, lo, hi) ((x) < (lo) ? (lo) : ((x) > (hi) ? (hi) : (x)))
inline void pinMode(int, int) {}
inline void digitalWrite(int, int) {}
inline void delay(unsigned long) {}
inline void delayMicroseconds(unsigned) {}
inline unsigned long pulseIn(int, int, unsigned long) { return 0; }
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(x) (void)(x)
#define portEXIT_CRITICAL(x) (void)(x)
'''
FAKES["esp_timer.h"] = r'''#pragma once
#include <cstdint>
typedef void* esp_timer_handle_t;
struct esp_timer_create_args_t { void (*callback)(void*); void* arg; int dispatch_method; const char* name; };
#define ESP_TIMER_TASK 0
#define ESP_OK 0
inline int esp_timer_create(const esp_timer_create_args_t*, esp_timer_handle_t*) { return 1; }  // no hardware timer on a PC
inline int esp_timer_start_once(esp_timer_handle_t, uint64_t) { return 0; }
inline int esp_timer_stop(esp_timer_handle_t) { return 0; }
'''
FAKES["firebase_uploader.h"] = r'''#pragma once
inline unsigned long long firebaseEpochMs() { return 1800000000000ULL; }
'''
FAKES["rtdb_client.h"] = r'''// Fake database: remembers the last write. Nothing goes on the network.
#pragma once
#include <Arduino.h>
struct RtdbClient {
  std::string path, body, reply;
  bool ok = true;
  unsigned long ts = 1;
  bool hasSystemId() const { return true; }
  bool get(const char*, String& out) { out = String(reply); return ok; }
  bool lastGetOk() const { return ok; }
  bool put(const char* p, const char* b) { path = p; body = b; return true; }
  unsigned long getTimestamp(const char*) { return ts; }
  bool patch(const char* path, const char* body) { return put(path, body); }
};
'''
FAKES["check.h"] = r'''#pragma once
#include <cstdio>
static int fails = 0;
#define CHECK(name, cond) do { bool ok_ = (cond); printf("%s  %s\n", ok_ ? "PASS" : "FAIL", name); if (!ok_) fails++; } while (0)
#define DONE() do { printf(fails ? "\n%d FAILED\n" : "\nALL PASSED\n", fails); return fails ? 1 : 0; } while (0)
'''


def run(branch, test_code):
    print(f"Testing the code of the branch you are on. This test is for: {branch}", flush=True)
    gxx = shutil.which(os.environ.get("CXX", "g++"))
    if not gxx:
        sys.exit("g++ not found. Install it, or add it to PATH, then open a new command prompt.")
    src = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "src")
    with tempfile.TemporaryDirectory() as tmp:
        shutil.copytree(src, tmp, dirs_exist_ok=True)          # the real firmware code
        for name, text in {**FAKES, "test.cpp": test_code}.items():  # fake hardware on top
            with open(os.path.join(tmp, name), "w", encoding="utf-8") as f:
                f.write(text)
        exe = os.path.join(tmp, "test.exe")
        flags = ["-std=gnu++17", "-D_POSIX_THREAD_SAFE_FUNCTIONS"]
        if os.name == "nt":
            flags.append("-static")  # so the test .exe does not depend on MinGW DLLs
        if subprocess.run([gxx, *flags, "-I", tmp, os.path.join(tmp, "test.cpp"), "-o", exe]).returncode:
            sys.exit("BUILD FAILED. Do not merge.")
        sys.exit(subprocess.run([exe]).returncode)
