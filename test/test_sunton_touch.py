"""Scripted touches on the 800x480 steppers: a tap is one step, a hold steps by 5 and its release adds nothing.

LVGL sends CLICKED after a long press too, so a stepper that takes taps with LV_EVENT_CLICKED instead of
SHORT_CLICKED steps once more when the finger lifts. Needs `pio run -e display-sim-8048`.
Run: python3 test/test_sunton_touch.py
"""
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PROGRAM = ROOT / ".pio/build/display-sim-8048/program"
TAP, HOLD = 80, 1500


def saved(screen: str, *touches: str) -> dict:
    """Settings the simulator saved after `touches` ("x,y,at_ms,hold_ms") on `screen`."""
    with tempfile.TemporaryDirectory() as cwd:
        args = [a for t in touches for a in ("--touch", t)]
        subprocess.run([str(PROGRAM), "--screen", screen, *args, "--screenshot", "end.bmp", "6000"], cwd=cwd,
                       env=dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software"),
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=120, check=True)
        return json.loads(Path(cwd, "sim_data/nvs/controller.json").read_text())


class Steppers(unittest.TestCase):
    # page, saved key, default, x/y of "+" and "-"
    STEPPERS = [("steam", "ts", 145, (752, 275), (584, 275)), ("water", "tw", 80, (752, 126), (584, 126))]

    def test_tap_and_hold(self):
        self.assertTrue(PROGRAM.exists(), "build it first: pio run -e display-sim-8048")
        for page, key, default, inc, dec in self.STEPPERS:
            for (x, y), sign in ((inc, 1), (dec, -1)):
                with self.subTest(page=page, sign=sign):
                    self.assertEqual(int(saved(page, f"{x},{y},2000,{TAP}")[key]) - default, sign)
                    held = (int(saved(page, f"{x},{y},2000,{HOLD}")[key]) - default) * sign
                    self.assertGreaterEqual(held, 10)
                    self.assertEqual(held % 5, 0, "the release after a hold added a step")


if __name__ == "__main__":
    sys.exit(unittest.main())
