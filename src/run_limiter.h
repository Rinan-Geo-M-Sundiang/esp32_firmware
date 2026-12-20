// run_limiter.h — the 30 s ceiling on any single pump or valve run.
//
// Pure logic (no Arduino, no pins), so it can be tested on a PC. load.h wraps
// it around real pins and adds a hardware timer, so the ceiling also holds
// when loop() is stuck inside a slow network call.
//
// Rule: an output may be on for at most MAX_RUN_MS in a row. Once it trips it
// stays off until the caller stops asking for it (demand goes false), so a
// pump that still "wants" to run cannot restart itself one tick later.
#pragma once

#define MAX_RUN_MS 30000UL

struct RunLimiter {
  bool          on        = false;   // output currently allowed on
  bool          tripped   = false;   // ceiling reached; stays off until demand drops
  unsigned long startMs   = 0;
  unsigned long endMs     = 0;       // when this run is cut: a shorter run length, else the ceiling

  // Call every loop with what the logic wants. Returns whether the output may be on.
  // `leftMs` is how long this run still has (0 = no shorter limit than the ceiling).
  bool step(bool want, unsigned long nowMs, unsigned long leftMs = 0) {
    if (!want)   { on = false; tripped = false; return false; }
    if (tripped) { on = false; return false; }
    bool starting = !on;
    if (starting) { on = true; startMs = nowMs; endMs = nowMs + MAX_RUN_MS; }
    if (leftMs) {
      unsigned long end = nowMs + (leftMs < MAX_RUN_MS ? leftMs : MAX_RUN_MS);
      if (end - startMs > MAX_RUN_MS) end = startMs + MAX_RUN_MS;
      // Ignore the up to 1 s jitter of a clock that counts whole seconds.
      long moved = (long)(end - endMs);
      if (starting || moved > 1500 || moved < -1500) endMs = end;
    }
    if ((long)(nowMs - endMs) >= 0) { on = false; tripped = true; return false; }
    return true;
  }

  // Called by the hardware timer. True if it just cut a run. A timer left over
  // from an earlier run (the output was off, or restarted since) does nothing.
  bool deadline(unsigned long nowMs) {
    if (!on || tripped) return false;
    if ((long)(nowMs - endMs) < 0) return false;
    on = false; tripped = true;
    return true;
  }
};