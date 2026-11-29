"""Pure logic for the e-Tanim hardware test plan (no serial/IO here, so it's
testable off-device — see test_core.py). Used by run_trial.py."""
from dataclasses import dataclass
from typing import List, Optional, Tuple
import re


@dataclass
class Trial:
    stimulus_ts: float        # PC time the stimulus was marked
    expect_fire: bool         # True: a matching Serial line is expected; False: it should stay off
    time_target: float        # seconds
    response_ts: Optional[float] = None  # PC time the matching Serial line appeared, or None

    @property
    def response_time(self) -> Optional[float]:
        if self.response_ts is None:
            return None
        return self.response_ts - self.stimulus_ts

    @property
    def correct(self) -> bool:
        """PRD §2: correct = ends in the expected state within the time target.
        Staying off when it should stay off counts as correct."""
        if self.expect_fire:
            rt = self.response_time
            return rt is not None and rt <= self.time_target
        return self.response_ts is None


def summarize(trials: List[Trial]) -> dict:
    """% correct, mean time, max time (PRD §6). Mean/max are over trials that
    actually produced a response time (a correctly-stayed-off trial has none)."""
    if not trials:
        raise ValueError("no trials")
    n = len(trials)
    pct_correct = 100.0 * sum(1 for t in trials if t.correct) / n
    times = [t.response_time for t in trials if t.response_time is not None]
    mean_time = sum(times) / len(times) if times else None
    max_time = max(times) if times else None
    return {"n": n, "pct_correct": pct_correct, "mean_time": mean_time, "max_time": max_time}


def find_response(log_lines: List[Tuple[float, str]], after_ts: float,
                   pattern: str, window_s: float) -> Optional[float]:
    """First timestamp >= after_ts, within after_ts+window_s, whose line matches
    `pattern`. `log_lines` is [(pc_timestamp, text), ...], in time order."""
    regex = re.compile(pattern)
    deadline = after_ts + window_s
    for ts, text in log_lines:
        if ts < after_ts:
            continue
        if ts > deadline:
            break
        if regex.search(text):
            return ts
    return None
