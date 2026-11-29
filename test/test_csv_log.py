import csv
import os
import tempfile
from csv_log import append_row, COLUMNS


def test_header_written_once_and_rows_appended():
    with tempfile.TemporaryDirectory() as d:
        path = os.path.join(d, "log.csv")
        append_row(path, {"test_id": "T2", "case": "A", "trial_no": 1})
        append_row(path, {"test_id": "T2", "case": "A", "trial_no": 2})
        with open(path) as f:
            rows = list(csv.DictReader(f))
        assert len(rows) == 2
        assert list(rows[0].keys()) == COLUMNS
        assert rows[1]["trial_no"] == "2"
        assert rows[0]["stimulus_time"] == ""  # missing key -> blank, not an error


if __name__ == "__main__":
    test_header_written_once_and_rows_appended()
    print("ok      test_header_written_once_and_rows_appended")
