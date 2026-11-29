#!/usr/bin/env python3
"""Runs one test case's 10 trials (PRD §2 'Per case'), live over Serial.

Usage:
  python run_trial.py --port /dev/ttyUSB0 --test T2 --case A --zone LOWLAND \
      --thresholds "lowland 70/60/80 vpd0.6" --log session.csv --raw raw.log

For T4 (manual override) pass --relay instead of --zone, e.g. --relay "control/relay_lowland".

Each of the 10 trials: you press Enter to mark the stimulus (apply the real
stimulus right after pressing it, per flowchart s2/s3), the tool then watches
the live Serial log for the matching line within the case's time target.

Offline reanalysis of an already-captured raw log (no serial port needed):
  python run_trial.py --replay raw.log --test T2 --case A --zone LOWLAND \
      --stimulus-times 101.0,250.0,... --log session.csv
"""
import argparse
import re
import sys
import time
from datetime import datetime, timezone

from cases import CASES
from core import Trial, summarize, find_response
from csv_log import append_row


def build_case(test_id: str, case_id: str, zone: str = None, relay: str = None):
    spec = CASES.get(test_id)
    if spec is None:
        sys.exit(f"Unknown test id: {test_id}")
    if spec.get("blocked"):
        sys.exit(f"{test_id} is blocked per the PRD (§3/§4) — not tested, not run.")
    case = spec["cases"].get(case_id)
    if case is None:
        sys.exit(f"Unknown case {case_id} for {test_id}. Known: {list(spec['cases'])}")
    pattern = case["pattern"]
    if "{zone}" in pattern:
        if not zone:
            sys.exit(f"{test_id} needs --zone (e.g. LOWLAND or HIGHLAND)")
        pattern = pattern.format(zone=zone)
    if "{relay}" in pattern:
        if not relay:
            sys.exit(f"{test_id} needs --relay (the Serial prefix it logs, e.g. LOWLAND)")
        pattern = pattern.format(relay=re.escape(relay))
    time_target = case.get("time_target", spec["time_target"])
    return pattern, case["expect_fire"], time_target, case["desc"]


def run_live(args, pattern, expect_fire, time_target):
    import serial_logger
    ser = serial_logger.open_port(args.port, args.baud)
    lines = []  # grows forever for this process's lifetime; fine for a test session
    gen = serial_logger.read_lines(ser, args.raw)

    def pump_lines_nonblocking(until_ts):
        # Pull whatever's arrived so far without blocking past `until_ts`.
        while time.time() <= until_ts:
            try:
                ts, text = next(gen)
                lines.append((ts, text))
            except StopIteration:
                break

    trials = []
    for i in range(1, args.trials + 1):
        input(f"[{args.test}/{args.case} trial {i}/{args.trials}] "
              f"Press Enter, then immediately apply the stimulus...")
        stimulus_ts = time.time()
        pump_lines_nonblocking(stimulus_ts + time_target + 0.5)  # drain + wait out the window
        response_ts = find_response(lines, stimulus_ts, pattern, time_target)
        t = Trial(stimulus_ts, expect_fire, time_target, response_ts)
        trials.append(t)
        log_trial(args, i, t, pattern)
        print(f"  -> {'correct' if t.correct else 'INCORRECT'}"
              f"{f', {t.response_time:.2f}s' if t.response_time is not None else ', no matching line'}")
    return trials


def run_replay(args, pattern, expect_fire, time_target):
    import serial_logger
    lines = serial_logger.load_raw_log(args.replay)
    stim_times = [float(x) for x in args.stimulus_times.split(",") if x.strip()]
    if not stim_times:
        sys.exit("--replay needs --stimulus-times (comma-separated PC epoch seconds)")
    trials = []
    for i, stimulus_ts in enumerate(stim_times, start=1):
        response_ts = find_response(lines, stimulus_ts, pattern, time_target)
        t = Trial(stimulus_ts, expect_fire, time_target, response_ts)
        trials.append(t)
        log_trial(args, i, t, pattern)
    return trials


def log_trial(args, trial_no, t: Trial, pattern):
    if not args.log:
        return
    append_row(args.log, {
        "date": datetime.now(timezone.utc).astimezone().date().isoformat(),
        "test_id": args.test,
        "case": args.case,
        "trial_no": trial_no,
        "stimulus_time": f"{t.stimulus_ts:.3f}",
        "serial_line_time": f"{t.response_ts:.3f}" if t.response_ts is not None else "",
        "response_time_s": f"{t.response_time:.2f}" if t.response_time is not None else "",
        "expected": pattern,
        "observed": "matched" if t.response_ts is not None else "no match",
        "correct": "Y" if t.correct else "N",
        "threshold_values": args.thresholds or "",
        "notes": args.notes or "",
    })


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--test", required=True, help="Test ID, e.g. T2")
    ap.add_argument("--case", required=True, help="Case letter/name, e.g. A")
    ap.add_argument("--zone", help="LOWLAND or HIGHLAND (T2)")
    ap.add_argument("--relay", help="Serial line prefix for the relay under test (T4)")
    ap.add_argument("--trials", type=int, default=10, help="Trials to run (PRD default: 10)")
    ap.add_argument("--port", help="Serial port, e.g. /dev/ttyUSB0 or COM3 (live mode)")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--raw", default="raw.log", help="Raw timestamped Serial log (live mode)")
    ap.add_argument("--replay", help="Reanalyze an existing raw log instead of a live port")
    ap.add_argument("--stimulus-times", help="Comma-separated PC epoch seconds (--replay mode)")
    ap.add_argument("--log", help="CSV to append the §6 trial rows to")
    ap.add_argument("--thresholds", help="Threshold values in force, copied into every row")
    ap.add_argument("--notes", help="Free-text note copied into every row")
    args = ap.parse_args()

    pattern, expect_fire, time_target, desc = build_case(args.test, args.case, args.zone, args.relay)
    print(f"{args.test}/{args.case}: {desc}")
    print(f"expect_fire={expect_fire}  time_target={time_target}s  pattern={pattern!r}")

    if args.replay:
        trials = run_replay(args, pattern, expect_fire, time_target)
    else:
        if not args.port:
            sys.exit("Live mode needs --port (or use --replay for offline reanalysis)")
        trials = run_live(args, pattern, expect_fire, time_target)

    s = summarize(trials)
    print(f"\n{args.test}/{args.case}: {s['n']} trials, {s['pct_correct']:.0f}% correct, "
          f"mean {s['mean_time']:.2f}s, max {s['max_time']:.2f}s" if s['mean_time'] is not None
          else f"\n{args.test}/{args.case}: {s['n']} trials, {s['pct_correct']:.0f}% correct "
               f"(no response times — every trial correctly stayed off)")


if __name__ == "__main__":
    main()
