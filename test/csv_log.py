"""Writes the PRD §6 log columns to a CSV, one row per trial."""
import csv
import os

COLUMNS = ["date", "test_id", "case", "trial_no", "stimulus_time", "serial_line_time",
           "response_time_s", "expected", "observed", "correct", "threshold_values", "notes"]


def append_row(path: str, row: dict):
    """row keys must be a subset of COLUMNS; missing keys are left blank."""
    is_new = not os.path.exists(path)
    with open(path, "a", newline="") as f:
        w = csv.DictWriter(f, fieldnames=COLUMNS)
        if is_new:
            w.writeheader()
        w.writerow({c: row.get(c, "") for c in COLUMNS})
