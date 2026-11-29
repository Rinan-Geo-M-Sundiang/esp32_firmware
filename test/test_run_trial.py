import re
from run_trial import build_case

def test_t4_relay_with_parentheses_matches_literally():
    pattern, _, _, _ = build_case("T4", "ON", relay="PUMP2(fertilizer)")
    assert re.search(pattern, "PUMP2(fertilizer) ON  (override)")
    assert not re.search(pattern, "PUMP2fertilizer ON")

def test_t4_off_pattern():
    pattern, _, _, _ = build_case("T4", "OFF", relay="LOWLAND")
    assert re.search(pattern, "LOWLAND OFF")
    assert not re.search(pattern, "LOWLAND ON")

if __name__ == "__main__":
    test_t4_relay_with_parentheses_matches_literally(); test_t4_off_pattern(); print("done")
