import os
import tempfile
from serial_logger import load_raw_log


def test_load_raw_log_round_trip():
    with tempfile.TemporaryDirectory() as d:
        path = os.path.join(d, "raw.log")
        with open(path, "w") as f:
            f.write("100.500\tLOWLAND ON\n")
            f.write("101.000\tPUMP ON\n")
            f.write("not a log line\n")  # malformed line is skipped, not an error
        lines = load_raw_log(path)
        assert lines == [(100.5, "LOWLAND ON"), (101.0, "PUMP ON")]


if __name__ == "__main__":
    test_load_raw_log_round_trip()
    print("ok      test_load_raw_log_round_trip")
