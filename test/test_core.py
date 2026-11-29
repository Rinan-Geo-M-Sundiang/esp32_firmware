"""Tests for core.py — run with: python -m pytest test_core.py  (or just: python test_core.py)"""
from core import Trial, summarize, find_response


# ---- Trial.correct / response_time ----------------------------------------

def test_fire_case_within_target_is_correct():
    t = Trial(stimulus_ts=100.0, expect_fire=True, time_target=10.0, response_ts=107.0)
    assert t.response_time == 7.0
    assert t.correct is True


def test_fire_case_too_slow_is_incorrect():
    t = Trial(stimulus_ts=100.0, expect_fire=True, time_target=10.0, response_ts=111.0)
    assert t.correct is False


def test_fire_case_exactly_at_target_is_correct():
    t = Trial(stimulus_ts=100.0, expect_fire=True, time_target=10.0, response_ts=110.0)
    assert t.correct is True


def test_fire_case_never_appeared_is_incorrect():
    t = Trial(stimulus_ts=100.0, expect_fire=True, time_target=10.0, response_ts=None)
    assert t.response_time is None
    assert t.correct is False


def test_stay_off_case_that_stayed_off_is_correct():
    # PRD §2: "Staying off when it should stay off counts as correct."
    t = Trial(stimulus_ts=100.0, expect_fire=False, time_target=30.0, response_ts=None)
    assert t.correct is True


def test_stay_off_case_that_fired_is_incorrect():
    t = Trial(stimulus_ts=100.0, expect_fire=False, time_target=30.0, response_ts=105.0)
    assert t.correct is False


# ---- summarize() -----------------------------------------------------------

def test_summarize_pct_and_times():
    trials = [
        Trial(0, True, 10.0, 5.0),    # correct, 5s
        Trial(0, True, 10.0, 8.0),    # correct, 8s
        Trial(0, True, 10.0, 12.0),   # incorrect (too slow), 12s — still has a time
        Trial(0, True, 10.0, None),   # incorrect, never fired, no time
    ]
    s = summarize(trials)
    assert s["n"] == 4
    assert s["pct_correct"] == 50.0
    assert s["mean_time"] == (5.0 + 8.0 + 12.0) / 3
    assert s["max_time"] == 12.0


def test_summarize_all_stay_off_correct_has_no_times():
    trials = [Trial(0, False, 30.0, None) for _ in range(10)]
    s = summarize(trials)
    assert s["pct_correct"] == 100.0
    assert s["mean_time"] is None
    assert s["max_time"] is None


def test_summarize_rejects_empty():
    try:
        summarize([])
        assert False, "expected ValueError"
    except ValueError:
        pass


# ---- find_response() -------------------------------------------------------

def test_find_response_matches_within_window():
    log = [(101.0, "SENSOR-1 temp=25"), (103.5, "LOWLAND ON"), (104.0, "PUMP ON")]
    ts = find_response(log, after_ts=100.0, pattern=r"\bLOWLAND ON\b", window_s=10.0)
    assert ts == 103.5


def test_find_response_ignores_lines_before_stimulus():
    log = [(99.0, "LOWLAND ON"), (105.0, "LOWLAND ON")]
    ts = find_response(log, after_ts=100.0, pattern=r"\bLOWLAND ON\b", window_s=10.0)
    assert ts == 105.0


def test_find_response_none_outside_window():
    log = [(200.0, "LOWLAND ON")]
    ts = find_response(log, after_ts=100.0, pattern=r"\bLOWLAND ON\b", window_s=10.0)
    assert ts is None


def test_find_response_none_when_absent():
    log = [(101.0, "SENSOR-1 temp=25")]
    ts = find_response(log, after_ts=100.0, pattern=r"\bLOWLAND ON\b", window_s=10.0)
    assert ts is None


if __name__ == "__main__":
    # zero-dependency fallback: run every test_* function directly
    import sys
    mod = sys.modules[__name__]
    names = [n for n in dir(mod) if n.startswith("test_")]
    failed = 0
    for n in names:
        try:
            getattr(mod, n)()
            print(f"ok      {n}")
        except Exception as e:
            failed += 1
            print(f"FAILED  {n}: {e}")
    print(f"\n{len(names) - failed}/{len(names)} passed")
    sys.exit(1 if failed else 0)
