"""Every 800x480 page looks the same whether it was built in a theme or switched to it at runtime.

A widget that applyThemeToWidgets() misses keeps the old theme's colours after a switch, which shows only on a
running screen. Each page is rendered in the simulator both ways. Numbers may differ between two runs, so colours
are compared, not pixels: a colour that the freshly built page does not use is a widget left behind.

Needs `pio run -e display-sim-8048`. Run: python3 test/test_sunton_theme.py
"""
import os
import subprocess
import sys
import tempfile
import unittest
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PROGRAM = ROOT / ".pio/build/display-sim-8048/program"
PAGES = [["--screen", s] for s in ("brew", "status", "profiles", "steam", "water", "grind", "info", "standby")]
PAGES += [["--screen", "brew", "--modal", m] for m in ("temp", "delete")]
MIN_PIXELS = 12  # a thin glyph in the wrong colour; anti-aliased edges of moving digits stay below this


def colours(bmp: Path) -> Counter:
    raw = bmp.read_bytes()
    body = raw[int.from_bytes(raw[10:14], "little"):]
    return Counter(body[i:i + 3] for i in range(0, 800 * 480 * 3, 3))


def render(cwd: str, page: list, theme: int, name: str) -> Counter:
    out = Path(cwd, name)
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software")
    subprocess.run([str(PROGRAM), *page, "--theme", str(theme), "--screenshot", str(out), "3500"], cwd=cwd, env=env,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=120, check=True)
    return colours(out)


def left_behind(page: list) -> list:
    """The theme is saved, and the next start builds the UI in it. So: switch, then start again."""
    with tempfile.TemporaryDirectory() as cwd:
        render(cwd, page, 0, "warmup.bmp")  # seeds profiles and settings, so every later run starts alike
        light_switched = render(cwd, page, 1, "a.bmp")
        light_built = render(cwd, page, 1, "b.bmp")
        dark_switched = render(cwd, page, 0, "c.bmp")
        dark_built = render(cwd, page, 0, "d.bmp")
    bad = []
    for theme, switched, built in (("light", light_switched, light_built), ("dark", dark_switched, dark_built)):
        for colour, n in switched.items():
            if n >= MIN_PIXELS and built[colour] * 4 < n:
                bad.append(f"{' '.join(page[1::2])}: {n} px of #{colour[::-1].hex()} left after switching to {theme}")
    return bad


class ThemeSwitch(unittest.TestCase):
    def test_no_widget_keeps_the_old_theme(self):
        self.assertTrue(PROGRAM.exists(), "build it first: pio run -e display-sim-8048")
        with ThreadPoolExecutor(max_workers=min(4, os.cpu_count() or 1)) as pool:
            bad = [line for lines in pool.map(left_behind, PAGES) for line in lines]
        self.assertEqual(bad, [], "re-colour these widgets in Sunton8048UI::applyThemeToWidgets()")


if __name__ == "__main__":
    sys.exit(unittest.main())
