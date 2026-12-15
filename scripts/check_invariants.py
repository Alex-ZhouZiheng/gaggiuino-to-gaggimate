#!/usr/bin/env python3
"""Static checks for the Gaggiuino port's safety and UI invariants.

Runs before every PlatformIO build (scripts/check_invariants_pre.py) and in CI. Each rule's message says why it
exists, so the rule needs no prose elsewhere. Usage: scripts/check_invariants.py [repo root]. Exit status 1 on
any violation.

A rule that is wrong for one line can be waived on that line, or the line above, with
`// invariant-ok: <rule> <reason>`. The reason is required.
"""
from __future__ import annotations

import re
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

CPP_SUFFIXES = {".c", ".cpp", ".h", ".hpp"}
PINS_HEADER = "lib/Stm32EspCompat/src/GaggiuinoPins.h"
STM32_ONLY_DIRS = ("lib/Stm32EspCompat/",)
# Shared with the upstream ESP32 build: Gaggiuino code here must sit under ARDUINO_ARCH_STM32.
SHARED_CONTROLLER_DIRS = ("lib/GaggiMateController/", "lib/NanoPbComm/", "src/controller/")
UI_DIR = "src/display/ui/sunton8048/"
FONT_DIR = UI_DIR + "fonts/"


@dataclass(frozen=True)
class Violation:
    rule: str
    path: str
    line: int
    message: str

    def __str__(self) -> str:
        return f"{self.path}:{self.line}: [{self.rule}] {self.message}"


# ---------------------------------------------------------------------------------------------------------------
# Source preparation


def strip_comments(text: str) -> str:
    """Blank out comments, keeping line structure and string literals."""
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if c in "\"'":
            j = i + 1
            while j < n and text[j] != c:
                j += 2 if text[j] == "\\" else 1
            out.append(text[i : j + 1])
            i = j + 1
        elif text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r"[^\n]", " ", text[i:j]))
            i = j
        else:
            out.append(c)
            i += 1
    return "".join(out)


def strip_strings(code: str) -> str:
    return re.sub(r'"(?:\\.|[^"\\])*"', '""', code)


def stm32_activity(lines: list[str]) -> list[str]:
    """Per line: 'stm32' if compiled only with ARDUINO_ARCH_STM32, 'esp32' if only without it, else 'both'."""
    stack: list[str] = []  # per open #if: 'stm32', 'esp32' or 'both'
    result = []
    for raw in lines:
        s = raw.strip()
        m = re.match(r"#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)", s)
        if m:
            kind, cond = m.group(1), m.group(2)
            mentions = "ARDUINO_ARCH_STM32" in cond
            negated = kind == "ifndef" or bool(re.search(r"!\s*defined\s*\(?\s*ARDUINO_ARCH_STM32", cond))
            if kind in ("if", "ifdef", "ifndef"):
                stack.append(("esp32" if negated else "stm32") if mentions and "||" not in cond else "both")
            elif kind == "elif" and stack:
                stack[-1] = "both"
            elif kind == "else" and stack:
                stack[-1] = {"stm32": "esp32", "esp32": "stm32"}.get(stack[-1], "both")
            elif kind == "endif" and stack:
                stack.pop()
            result.append("both")
            continue
        state = "both"
        for s_ in stack:
            if s_ != "both":
                state = s_
        result.append(state)
    return result


def waived(raw_lines: list[str], index: int, rule: str) -> bool:
    for k in (index, index - 1):
        if 0 <= k < len(raw_lines):
            m = re.search(r"invariant-ok:\s*([\w-]+)\s+\S", raw_lines[k])
            if m and m.group(1) == rule:
                return True
    return False


class Source:
    def __init__(self, rel: str, text: str):
        self.rel = rel
        self.raw = text.split("\n")
        self.code = strip_comments(text).split("\n")
        self.bare = [strip_strings(line) for line in self.code]
        self.activity = stm32_activity(self.code)


# ---------------------------------------------------------------------------------------------------------------
# Safety rules (STM32 controller)

MAINS_WRITE = re.compile(
    r"GPIO[AC]\s*->\s*(BSRR|ODR|BRR)\s*[|&^]?=.*\b(boilerBit|gateBit|valveBit)\b"
    r"|\bdigitalWrite\s*\(\s*(coffee::)?(boilerPin|gatePin|valvePin)\b"
    r"|\bHAL_GPIO_WritePin\s*\("
    r"|\bTIM2\s*->\s*CR1\s*\|=\s*TIM_CR1_CEN"
)
# A write that can only switch outputs off is always allowed: that is what safe-off does.
OFF_ONLY = re.compile(r"\+\s*16\s*\)|<<\s*\(?\s*16\b|\)\s*<<\s*16|1u\s*<<\s*\(\s*16\s*\+")
BLOCKING = re.compile(
    r"\b(delay|delayMicroseconds|vTaskDelay|vTaskDelayUntil|xSemaphoreTake|xQueueReceive|xQueueSend\w*|"
    r"ulTaskNotifyTake|xEventGroupWaitBits|printf)\s*\("
    r"|\bSerial\w*\s*\.|\.lock\s*\(\s*\)|std::lock_guard|std::unique_lock"
)
GUARD_DECL = re.compile(r"\b(coffee::)?Guard\s+\w+\s*[;{(]")
MAINS_PIN_NAMES = re.compile(r"\b(PA15|PA_15|PA1|PA_1|PC13|PC_13)\b")


def stm32_lines(src: Source) -> list[str]:
    """The code as the STM32 build sees it: lines compiled only for ESP32 are blanked."""
    return [line if act != "esp32" else "" for line, act in zip(src.bare, src.activity)]


def guard_scopes(src: Source):
    """Yield (guard_line, end_line) for every coffee::Guard, end_line being where its block closes."""
    lines = stm32_lines(src)
    depth_at: list[int] = []
    depth = 0
    for line in lines:
        depth_at.append(depth)
        depth += line.count("{") - line.count("}")
    for i, line in enumerate(lines):
        if not GUARD_DECL.search(line) or "struct Guard" in line or "SoftWireBus::Guard" in line:
            continue
        d = depth_at[i] + line.count("{") - line.count("}")
        j, depth = i, d
        while j + 1 < len(lines):
            j += 1
            depth += lines[j].count("{") - lines[j].count("}")
            if depth < d:
                break
        yield i, j


def check_safety(src: Source) -> list[Violation]:
    out: list[Violation] = []
    rel = src.rel
    controller_side = rel.startswith(STM32_ONLY_DIRS + SHARED_CONTROLLER_DIRS)
    if not controller_side:
        return out
    scopes = list(guard_scopes(src))

    for i, line in enumerate(src.bare):
        n = i + 1
        if rel != PINS_HEADER and src.activity[i] != "esp32" and MAINS_PIN_NAMES.search(line):
            if not waived(src.raw, i, "mains-pin-names"):
                out.append(Violation("mains-pin-names", rel, n,
                    "mains pins are named only in GaggiuinoPins.h; use coffee::boilerPin/gatePin/valvePin "
                    "or the *Bit constants, so a pin fact lives in one reviewed place"))

        if (src.activity[i] != "esp32" and re.search(r"\bSerial(USB)?\s*\.\s*(print|printf|println|write|flush)\b", line)
                and not waived(src.raw, i, "controller-serial")):
            out.append(Violation("controller-serial", rel, n,
                "Serial output blocks when no USB host reads it, and in the machine none does; use ESP_LOGx, which "
                "queues without waiting"))

        if src.activity[i] != "esp32" and MAINS_WRITE.search(line) and not OFF_ONLY.search(line):
            if rel == PINS_HEADER or waived(src.raw, i, "mains-write-guard"):
                continue
            inside = [(g, e) for g, e in scopes if g < i <= e]
            if not inside:
                out.append(Violation("mains-write-guard", rel, n,
                    "a write that can energize a 230 V output must sit inside a coffee::Guard scope"))
                continue
            g = max(s[0] for s in inside)
            between = " ".join(stm32_lines(src)[g : i + 1])
            missing = [t for t in ("faults", "generation") if not re.search(rf"\b{t}\b", between)]
            if missing:
                out.append(Violation("mains-write-guard", rel, n,
                    "inside the Guard, check " + " and ".join("coffee::" + t for t in missing) +
                    " before writing a mains output, so a latched fault or a superseded command cannot energize it"))

    for g, e in scopes:
        for i in range(g + 1, e + 1):
            if src.activity[i] != "esp32" and BLOCKING.search(src.bare[i]) and not waived(src.raw, i, "guard-nonblocking"):
                out.append(Violation("guard-nonblocking", rel, i + 1,
                    "no blocking or logging call inside coffee::Guard: interrupts are masked, the zero-cross ISR "
                    "and the supervisor stall, and the watchdog can fire with an output energized"))

    if rel.startswith(SHARED_CONTROLLER_DIRS):
        for i, line in enumerate(src.bare):
            if src.activity[i] == "stm32":
                continue
            if re.search(r"\bcoffee::|#\s*include\s*[<\"]Gaggiuino\w*\.h|\bGPIO[A-I]\s*->|\bTIM[25]\s*->", line):
                if not waived(src.raw, i, "stm32-isolation"):
                    out.append(Violation("stm32-isolation", rel, i + 1,
                        "Gaggiuino-only code in a shared file goes under #ifdef ARDUINO_ARCH_STM32, so the upstream "
                        "ESP32 build and its behaviour stay unchanged"))
    return out


# ---------------------------------------------------------------------------------------------------------------
# UI rules (Sunton 800x480)

ARDUINO_MACROS = {"WIFI_OFF", "WIFI_AP", "WIFI_STA", "MIN", "MAX", "HIGH", "LOW", "INPUT", "OUTPUT", "DEFAULT",
                  "CHANGE", "RISING", "FALLING", "PI", "DEG_TO_RAD", "SERIAL", "DISPLAY", "abs", "round", "min",
                  "max", "B1", "B0", "F", "BIT", "LED_BUILTIN"}
STRING = re.compile(r'"((?:\\.|[^"\\])*)"')
FMT_SPEC = re.compile(r"%[-+ #0]*\d*(?:\.\d+)?(?:hh|h|ll|l|z)?[diouxXfFeEgGcsp%]")
EMOJI = re.compile("[\U0001F000-\U0001FAFF\u2600-\u27BF\u2B00-\u2BFF\uFE0F]")
EYEBROW = re.compile(r"^\s*(//|#)?\s*\d{1,2}\s*[—–-]\s*[A-Z]")
FAKE_BADGES = {"LIVE", "VERIFIED", "SYNCED", "OPTIMAL", "ONLINE"}


def decode_c_string(s: str) -> str:
    """Decode a C string literal body (escapes, \\x UTF-8 bytes) to text."""
    raw = bytearray()
    i = 0
    while i < len(s):
        c = s[i]
        if c == "\\" and i + 1 < len(s):
            e = s[i + 1]
            if e == "x":
                m = re.match(r"[0-9A-Fa-f]{1,2}", s[i + 2 :])
                raw.append(int(m.group(0), 16))
                i += 2 + len(m.group(0))
                continue
            raw += {"n": b"\n", "t": b"\t", "0": b"\0"}.get(e, e.encode())
            i += 2
        else:
            raw += c.encode()
            i += 1
    return raw.decode("utf-8", errors="replace")


def font_coverage(root: Path) -> dict[str, set[int]]:
    fonts = {}
    for f in sorted((root / FONT_DIR).glob("font_*.c")):
        text = f.read_text(encoding="utf-8", errors="replace")
        lists = {m.group(1): [int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]+", m.group(2))]
                 for m in re.finditer(r"unicode_list_(\d+)\[\]\s*=\s*\{([^}]*)\}", text)}
        cps: set[int] = set()
        for m in re.finditer(r"\.range_start\s*=\s*(\d+),\s*\.range_length\s*=\s*(\d+).*?"
                             r"\.unicode_list\s*=\s*(NULL|unicode_list_(\d+))", text, re.S):
            start, length = int(m.group(1)), int(m.group(2))
            if m.group(3) == "NULL":
                cps.update(range(start, start + length))
            else:
                cps.update(start + off for off in lists[m.group(4)])
        fonts[f.stem] = cps
    return fonts


# Text shown before data arrives (boot, no NTP, no sensor). Set on a label through a variable, so the label-literal
# scan below cannot see it. Each entry: (font, text); every character must exist in the font.
FALLBACK_TEXT = [
    ("font_num_112", "--:-- 0123456789.AMPM"),
    ("font_num_72", "--.-0123456789g"),
    ("font_num_36", "--0123456789°"),
]


def check_ui(root: Path, sources: list[Source]) -> list[Violation]:
    out: list[Violation] = []
    fonts = font_coverage(root)
    for font, text in FALLBACK_TEXT:
        if font not in fonts:
            out.append(Violation("ui-unknown-font", "scripts/check_invariants.py", 1,
                f"FALLBACK_TEXT names {font}, which is not in {FONT_DIR}: after a font rename the glyph check would "
                "silently stop running, so update FALLBACK_TEXT"))
        else:
            missing = sorted({c for c in text if ord(c) not in fonts[font]})
            if missing:
                out.append(Violation("ui-glyphs", FONT_DIR + font + ".c", 1,
                    f"fallback/boot text needs glyphs {missing!r}; regenerate the font with them (lv_font_conv -r)"))

    for src in sources:
        if not src.rel.startswith(UI_DIR) or src.rel.startswith(FONT_DIR):
            continue
        joined = "\n".join(src.code)
        label_font: dict[str, str] = {}
        for m in re.finditer(r"(\w+)\s*=\s*(?:ui8048::)?makeLabel\s*\([^;]*?&(font_\w+)", joined):
            label_font[m.group(1)] = m.group(2)
        for m in re.finditer(r"lv_obj_set_style_text_font\s*\(\s*(\w+)\s*,\s*&(font_\w+)", joined):
            label_font.setdefault(m.group(1), m.group(2))

        def line_of(pos: int) -> int:
            return joined.count("\n", 0, pos) + 1

        def check_text(text: str, font: str, pos: int, origin: str):
            if font not in fonts:
                out.append(Violation("ui-unknown-font", src.rel, line_of(pos), f"{font} has no file in {FONT_DIR}"))
                return
            if font.startswith("font_icons"):
                return
            text = FMT_SPEC.sub("", text)
            missing = sorted({c for c in text if ord(c) not in fonts[font] and c not in "\n"})
            if missing:
                ln = line_of(pos)
                if not waived(src.raw, ln - 1, "ui-glyphs"):
                    out.append(Violation("ui-glyphs", src.rel, ln,
                        f"{origin} renders {missing!r}, which {font} does not contain (shows as tofu boxes); "
                        "add the glyphs to the font or change the text"))

        for m in re.finditer(r"makeLabel\s*\(\s*[^,]+,\s*\"((?:\\.|[^\"\\])*)\"\s*,\s*&(font_\w+)", joined):
            check_text(decode_c_string(m.group(1)), m.group(2), m.start(), "label")
        for m in re.finditer(r"lv_label_set_text(?:_fmt|_static)?\s*\(\s*(\w+)\s*,\s*\"((?:\\.|[^\"\\])*)\"", joined):
            if m.group(1) in label_font:
                check_text(decode_c_string(m.group(2)), label_font[m.group(1)], m.start(), m.group(1))

        for m in STRING.finditer(joined):
            text = decode_c_string(m.group(1))
            ln = line_of(m.start())
            if (EMOJI.search(text) or EYEBROW.search(text) or text.strip() in FAKE_BADGES) and not waived(
                    src.raw, ln - 1, "ui-copy"):
                out.append(Violation("ui-copy", src.rel, ln,
                    "no emoji, numbered eyebrow headings or static LIVE/VERIFIED-style badges in UI text; "
                    "icons come from the Lucide fonts, badges only for real warnings"))

        # LVGL fires CLICKED after a long press too, so a stepper with long-press repeat would step twice.
        long_pressed = set(re.findall(r"lv_obj_add_event_cb\s*\(\s*(\w+)[^;]*LV_EVENT_LONG_PRESSED", joined))
        for m in re.finditer(r"lv_obj_add_event_cb\s*\(\s*(\w+)[^;]*?\bLV_EVENT_CLICKED\b", joined):
            if m.group(1) in long_pressed and not waived(src.raw, line_of(m.end()) - 1, "ui-click-longpress"):
                out.append(Violation("ui-click-longpress", src.rel, line_of(m.end()),
                    f"{m.group(1)} handles LONG_PRESSED, so its tap handler must use LV_EVENT_SHORT_CLICKED: "
                    "LV_EVENT_CLICKED also fires when a long press is released"))

        # LVGL 8.4 clips the leading children of a content-sized flex track aligned to END.
        content_sized = set(re.findall(r"lv_obj_set_(?:width|size)\s*\(\s*(\w+)\s*,\s*LV_SIZE_CONTENT", joined))
        for i, line in enumerate(src.bare):
            stmt = line
            bad = ("LV_SIZE_CONTENT" in stmt and re.search(r"makeFlex(Row|Col)\s*\(", stmt)
                   and re.search(r"makeFlex\w+\s*\([^,]*,\s*LV_SIZE_CONTENT\s*,[^,]*,\s*LV_FLEX_ALIGN_END", stmt))
            m = re.search(r"lv_obj_set_flex_align\s*\(\s*(\w+)\s*,\s*LV_FLEX_ALIGN_END", stmt)
            if (bad or (m and m.group(1) in content_sized)) and not waived(src.raw, i, "ui-flex-end"):
                out.append(Violation("ui-flex-end", src.rel, i + 1,
                    "LV_FLEX_ALIGN_END on an LV_SIZE_CONTENT track clips its first children in LVGL 8.4; align START "
                    "and right-align from the parent (SPACE_BETWEEN or a flex_grow spacer)"))

        for i, line in enumerate(src.bare):
            if re.search(r"lv_color_hex\s*\(\s*0x[0-9A-Fa-f]+", line) and not src.rel.endswith("Theme8048.h"):
                if not waived(src.raw, i, "ui-theme-color"):
                    out.append(Violation("ui-theme-color", src.rel, i + 1,
                        "colours come from the palette (Theme8048.h) so Dark and Light both work; a fixed colour "
                        "needs `// invariant-ok: ui-theme-color <why>`"))

        # "Current" target temperature depends on controller->mode, which can differ from the page on screen.
        if not src.rel.endswith("Sunton8048UI.cpp"):
            for i, line in enumerate(src.bare):
                if re.search(r"controller\s*->\s*[gs]etTargetTemp\s*\(", line) and not waived(src.raw, i, "ui-temp-target"):
                    out.append(Violation("ui-temp-target", src.rel, i + 1,
                        "a page must use getTempForTarget/setTempForTarget with its own TempModalTarget: "
                        "controller->get/setTargetTemp follow the controller's mode, so Brew could overwrite the "
                        "steam temperature"))

        for m in re.finditer(r"\bLV_SYMBOL_\w+", joined):
            out.append(Violation("ui-copy", src.rel, line_of(m.start()),
                "icons come from ui8048::icons (Lucide); the Barlow fonts have no LV_SYMBOL glyphs"))

        if src.rel.endswith("Fonts8048.h"):
            for m in re.finditer(r"constexpr\s+const\s+char\s*\*\s*(\w+)\s*=", joined):
                if m.group(1) in ARDUINO_MACROS:
                    out.append(Violation("ui-icon-name", src.rel, line_of(m.start()),
                        f"{m.group(1)} is an Arduino/ESP-IDF macro on the device build (the simulator compiles it, "
                        "the ESP32-S3 build does not); rename it"))
    return out


def check_fonts(root: Path) -> list[Violation]:
    """Each generated font matches its entry in gen_sunton8048_fonts.py, so nobody edits one by hand."""
    gen = root / "scripts/gen_sunton8048_fonts.py"
    if not gen.exists():
        return []
    text = gen.read_text(encoding="utf-8")
    ranges = dict(re.findall(r'^(\w+_RANGE) = "([^"]+)"', text, re.M))
    table = {m[0]: (m[1], ranges[m[2]]) for m in re.findall(r'\("(font_\w+)", \w+, (\d+), \w+, (\w+)\)', text)}
    out = []
    files = {f.stem: f for f in (root / FONT_DIR).glob("font_*.c") if not f.stem.startswith("font_icons")}
    for name in sorted(files.keys() | table.keys()):
        opts = files[name].read_text(encoding="utf-8", errors="replace")[:1000] if name in files else ""
        m = re.search(r"--size (\d+) -r (\S+)", opts)
        if name not in table or not m or (m.group(1), m.group(2)) != table[name]:
            out.append(Violation("ui-font-generated", FONT_DIR + name + ".c", 1,
                "font and scripts/gen_sunton8048_fonts.py disagree (size, glyph range or name): change the table "
                "there and regenerate; never edit or add a font by hand"))
    return out


# ---------------------------------------------------------------------------------------------------------------
# Repository rules


def check_repo(root: Path) -> list[Violation]:
    out = []
    tracked = subprocess.run(["git", "ls-files", "--", "research"], cwd=root, capture_output=True, text=True)
    if tracked.returncode == 0 and tracked.stdout.strip():
        out.append(Violation("research-untracked", "research/", 1,
            "research/ holds reverse-engineering material that must never be committed; git rm --cached it"))
    for agents, claude in (("AGENTS.md", "CLAUDE.md"),):
        a, c = root / agents, root / claude
        if a.exists() and c.exists() and not a.is_symlink() and a.read_bytes() != c.read_bytes():
            out.append(Violation("agent-text-mirror", agents, 1, f"{agents} must match {claude} (or be a symlink)"))
    # Instructions that name a missing file or build environment mislead every agent that reads them.
    ini = root / "platformio.ini"
    envs = set(re.findall(r"^\[env:([\w-]+)\]", ini.read_text(encoding="utf-8"), re.M)) if ini.exists() else set()
    texts = [root / "AGENTS.md", root / "CLAUDE.md", *root.glob(".agents/skills/**/*.md"), *root.glob(".claude/skills/**/*.md")]
    for f in texts:
        if not f.exists():
            continue
        for n, line in enumerate(f.read_text(encoding="utf-8").split("\n"), 1):
            for ref in re.findall(r"`((?:lib|src|scripts|docs|boards|test|sim|\.github)/[\w./-]+)`", line):
                if not (root / ref).exists() and not subprocess.run(
                        ["git", "check-ignore", "-q", ref], cwd=root, capture_output=True).returncode == 0:
                    out.append(Violation("agent-text-refs", f.relative_to(root).as_posix(), n, f"{ref} does not exist"))
            for env in re.findall(r"\bpio run (?:-j \d+ )?-e ([\w-]+)", line) if envs else []:
                if env not in envs:
                    out.append(Violation("agent-text-refs", f.relative_to(root).as_posix(), n,
                                         f"platformio.ini has no env {env}"))
    return out


def collect(root: Path) -> list[Source]:
    sources = []
    for top in ("lib/Stm32EspCompat", "lib/GaggiMateController", "lib/NanoPbComm", "src/controller", UI_DIR):
        for p in sorted((root / top).rglob("*")):
            if p.suffix in CPP_SUFFIXES and p.is_file() and "/fonts/" not in p.as_posix():
                sources.append(Source(p.relative_to(root).as_posix(), p.read_text(encoding="utf-8", errors="replace")))
    return sources


def run(root: Path) -> list[Violation]:
    sources = collect(root)
    violations = []
    for src in sources:
        violations += check_safety(src)
    violations += check_ui(root, sources)
    violations += check_fonts(root)
    violations += check_repo(root)
    return violations


def main(argv: list[str]) -> int:
    root = Path(argv[1] if len(argv) > 1 else Path(__file__).resolve().parent.parent)
    violations = run(root)
    for v in violations:
        print(v, file=sys.stderr)
    if violations:
        print(f"check_invariants: {len(violations)} violation(s)", file=sys.stderr)
        return 1
    print("check_invariants: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
