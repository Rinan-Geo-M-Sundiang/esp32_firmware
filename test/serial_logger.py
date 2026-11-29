"""Reads the ESP32's Serial output, timestamps every line with the PC clock
(sync the PC with NTP first — PRD §3 item 6), and appends it to a raw log
file as "<epoch.ms>\t<line>". Also keeps the lines in memory so run_trial.py
can search them live with core.find_response().

Needs pyserial: pip install pyserial
"""
import time


def open_port(port: str, baud: int = 115200):
    import serial  # imported here so core.py/tests never need pyserial installed
    return serial.Serial(port, baud, timeout=0.2)


def read_lines(ser, raw_log_path: str):
    """Generator: yields (timestamp, text) for each new Serial line, forever,
    appending the same to raw_log_path as it goes. Blank lines are skipped."""
    with open(raw_log_path, "a", buffering=1) as raw:
        while True:
            try:
                line = ser.readline().decode("utf-8", errors="replace").rstrip("\r\n")
            except Exception:
                continue
            if not line:
                continue
            ts = time.time()
            raw.write(f"{ts:.3f}\t{line}\n")
            yield ts, line


def load_raw_log(raw_log_path: str):
    """Reads a raw log file back into [(ts, text), ...] for offline reanalysis."""
    out = []
    with open(raw_log_path) as f:
        for line in f:
            if "\t" not in line:
                continue
            ts_str, text = line.split("\t", 1)
            try:
                out.append((float(ts_str), text.rstrip("\n")))
            except ValueError:
                continue
    return out
