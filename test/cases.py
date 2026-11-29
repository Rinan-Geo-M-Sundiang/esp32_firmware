"""Test cases from the PRD (§5), kept as data so run_trial.py has no
hardcoded knowledge of any one test. T5/T6 are included but marked blocked
per §3/§4 of the PRD; run_trial.py refuses to run a blocked case."""

# time_target is the PRD's time target column (seconds); for a "stays off"
# case the target is the observation window named in the PRD text.
CASES = {
    "T2": {
        "zone_param": True,  # run once per zone (lowland/highland)
        "time_target": 10.0,
        "cases": {
            "A": {"desc": "Normal start: moisture emergency<x<=normal, VPD>=0.6",
                  "expect_fire": True, "pattern": r"\b{zone} ON\b"},
            "B": {"desc": "Emergency start: moisture<=emergency, VPD<0.6",
                  "expect_fire": True, "pattern": r"\b{zone} ON\b"},
            "C": {"desc": "Normal blocked: same moisture as A, VPD<0.6",
                  "expect_fire": False, "pattern": r"\b{zone} ON\b", "time_target": 30.0},
            "D": {"desc": "Stop: running, then moisture>=80",
                  "expect_fire": True, "pattern": r"\b{zone} OFF\b"},
            "E": {"desc": "Sensor fault: unplug a DHT during a run, then try a start",
                  "expect_fire": False, "pattern": r"\b{zone} ON\b"},
        },
    },
    "T3": {
        "zone_param": False,
        "time_target": 2.0,
        "cases": {
            "A": {"desc": "In window, scheduled weekday", "expect_fire": True,
                  "pattern": r"PUMP2\(fertilizer\) ON"},
            "B": {"desc": "Window end", "expect_fire": True,
                  "pattern": r"PUMP2\(fertilizer\) OFF"},
            "C": {"desc": "Wrong weekday", "expect_fire": False,
                  "pattern": r"PUMP2\(fertilizer\) ON", "time_target": 60.0},
            "D": {"desc": "Outside window", "expect_fire": False,
                  "pattern": r"PUMP2\(fertilizer\) ON", "time_target": 60.0},
        },
    },
    "T4": {
        "zone_param": False,
        "time_target": 10.0,
        "cases": {
            "ON": {"desc": "Dashboard Turn On click", "expect_fire": True,
                   "pattern": r"{relay} ON"},
            "OFF": {"desc": "Dashboard Turn Off click", "expect_fire": True,
                    "pattern": r"{relay} OFF"},
        },
    },
    "T6": {
        "zone_param": False,
        "time_target": 10.0,
        "blocked": True,  # PRD §4: blocked until the solenoid is proven on GPIO 21
        "cases": {
            "A": {"desc": "Temp>=32C: ON", "expect_fire": True, "pattern": r"PUMP3\(misting\) ON"},
            "B": {"desc": "Humidity<=70%: ON", "expect_fire": True, "pattern": r"PUMP3\(misting\) ON"},
            "C": {"desc": "Both normal: OFF", "expect_fire": False, "pattern": r"PUMP3\(misting\) ON"},
            "D": {"desc": "Water tank unsafe (needs T5): OFF", "expect_fire": False,
                  "pattern": r"PUMP3\(misting\) ON"},
        },
    },
    "T5": {
        "zone_param": False,
        "time_target": 10.0,
        "blocked": True,  # PRD §3 item 3 / §4: tanks not ready
        "cases": {},
    },
}
