"""Tests for scripts/check_invariants.py: each rule fires on a known-bad snippet and the real tree is clean.

Run: python3 -m unittest test/test_check_invariants.py
"""
import importlib.util
import shutil
import sys
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location("check_invariants", ROOT / "scripts" / "check_invariants.py")
ci = importlib.util.module_from_spec(spec)
sys.modules["check_invariants"] = ci
spec.loader.exec_module(ci)


def safety(rel, text):
    return [v.rule for v in ci.check_safety(ci.Source(rel, text))]


RELAY = "lib/GaggiMateController/src/peripherals/SimpleRelay.cpp"


class SafetyRules(unittest.TestCase):
    def test_guarded_write_with_checks_passes(self):
        code = """
#ifdef ARDUINO_ARCH_STM32
void f(bool on) {
    coffee::Guard lock;
    ++coffee::generation[coffee::Valve];
    on = on && !coffee::faults;
    GPIOC->BSRR = 1u << (coffee::valveBit + (on ? 0 : 16));
}
#endif
"""
        self.assertEqual(safety(RELAY, code), [])

    def test_unguarded_write_fails(self):
        code = "#ifdef ARDUINO_ARCH_STM32\nvoid f(bool on) { GPIOC->BSRR = 1u << (coffee::valveBit + (on ? 0 : 16)); }\n#endif\n"
        self.assertEqual(safety(RELAY, code), ["mains-write-guard"])

    def test_guard_without_fault_and_generation_checks_fails(self):
        code = "#ifdef ARDUINO_ARCH_STM32\nvoid f(bool on) {\n coffee::Guard lock;\n GPIOA->BSRR = 1u << (coffee::boilerBit + (on ? 0 : 16));\n}\n#endif\n"
        self.assertEqual(safety(RELAY, code), ["mains-write-guard"])

    def test_off_only_write_needs_no_guard(self):
        code = "void off() { GPIOA->BSRR = 1u << (coffee::gateBit + 16); GPIOC->BSRR = 1u << (16 + coffee::valveBit); }\n"
        self.assertEqual(safety("lib/Stm32EspCompat/src/X.cpp", code), [])

    def test_digitalwrite_and_timer_start_count_as_mains_writes(self):
        self.assertEqual(safety("lib/Stm32EspCompat/src/X.cpp", "void f() { digitalWrite(coffee::gatePin, HIGH); }\n"),
                         ["mains-write-guard"])
        self.assertEqual(safety("lib/Stm32EspCompat/src/X.cpp", "void f() { TIM2->CR1 |= TIM_CR1_CEN; }\n"),
                         ["mains-write-guard"])

    def test_blocking_call_in_guard_fails(self):
        for call in ("delay(5);", "Serial.println(x);", "vTaskDelay(1);", "xSemaphoreTake(m, portMAX_DELAY);", "m.lock();"):
            code = f"void f() {{\n coffee::Guard lock;\n {call}\n}}\nvoid g() {{ delay(5); }}\n"
            self.assertIn("guard-nonblocking", safety("lib/Stm32EspCompat/src/X.cpp", code), call)

    def test_controller_must_not_print_to_serial(self):
        self.assertEqual(safety("lib/Stm32EspCompat/src/X.cpp", "void f() { Serial.println(1); }\n"), ["controller-serial"])
        self.assertEqual(safety(RELAY, "#ifndef ARDUINO_ARCH_STM32\nvoid f() { Serial.println(1); }\n#endif\n"), [])

    def test_esp32_branch_is_not_inside_the_guard(self):
        code = """void f() {
#ifdef ARDUINO_ARCH_STM32
    coffee::Guard lock;
    if (coffee::faults) return;
#else
    if (x) {
        delay(5);
    }
#endif
}
"""
        self.assertEqual(safety(RELAY, code), [])

    def test_gaggiuino_code_outside_ifdef_in_shared_file_fails(self):
        self.assertEqual(safety(RELAY, "void f() { coffee::inhibit(coffee::Thermal); }\n"), ["stm32-isolation"])
        self.assertEqual(safety(RELAY, "#include <GaggiuinoSafety.h>\n"), ["stm32-isolation"])
        self.assertEqual(safety(RELAY, "#ifdef ARDUINO_ARCH_STM32\n#include <GaggiuinoSafety.h>\n#endif\n"), [])
        self.assertEqual(safety(RELAY, "#ifndef ARDUINO_ARCH_STM32\nint a;\n#else\ncoffee::clear(x);\n#endif\n"), [])

    def test_stm32_only_library_may_use_coffee_freely(self):
        self.assertEqual(safety("lib/Stm32EspCompat/src/X.cpp", "void f() { coffee::inhibit(coffee::Thermal); }\n"), [])

    def test_pin_names_live_only_in_pins_header(self):
        self.assertEqual(safety("lib/Stm32EspCompat/src/X.cpp", "auto p = PA15;\n"), ["mains-pin-names"])
        self.assertEqual(safety("lib/Stm32EspCompat/src/X.cpp", "// PA15 in a comment\nlog(\"PA15\");\n"), [])
        self.assertEqual(safety(ci.PINS_HEADER, "constexpr uint8_t boilerPin = PA15;\n"), [])

    def test_waiver_needs_rule_and_reason(self):
        bad = "void f() { TIM2->CR1 |= TIM_CR1_CEN; } // invariant-ok: mains-write-guard\n"
        good = "void f() { TIM2->CR1 |= TIM_CR1_CEN; } // invariant-ok: mains-write-guard checked above\n"
        self.assertEqual(safety("lib/Stm32EspCompat/src/X.cpp", bad), ["mains-write-guard"])
        self.assertEqual(safety("lib/Stm32EspCompat/src/X.cpp", good), [])


class RealTreeMutations(unittest.TestCase):
    """Removing a real safety check from the real sources must be caught."""

    def mutate(self, rel, old, new):
        text = (ROOT / rel).read_text()
        self.assertIn(old, text, f"fixture drifted: {rel} no longer contains {old!r}")
        return safety(rel, text.replace(old, new, 1))

    def test_real_tree_is_clean(self):
        self.assertEqual([str(v) for v in ci.run(ROOT)], [])

    def test_dropping_valve_fault_check_is_caught(self):
        rules = self.mutate(RELAY, "this->state = state && !coffee::faults;", "this->state = state;")
        rules += self.mutate(RELAY, "        ++coffee::generation[coffee::Valve];\n", "")
        self.assertEqual(rules, ["mains-write-guard", "mains-write-guard"])

    def test_dropping_valve_guard_is_caught(self):
        self.assertIn("mains-write-guard", self.mutate(RELAY, "        coffee::Guard lock;\n        ++coffee", "        ++coffee"))

    def test_delay_in_heater_guard_is_caught(self):
        rel = "lib/GaggiMateController/src/peripherals/Heater.cpp"
        self.assertIn("guard-nonblocking", self.mutate(rel, "commandGeneration = ++coffee::generation[coffee::Boiler];",
                                                       "commandGeneration = ++coffee::generation[coffee::Boiler]; delay(1);"))


def ui_tree(files):
    tmp = Path(tempfile.mkdtemp())
    (tmp / ci.FONT_DIR).mkdir(parents=True)
    for font in (ROOT / ci.FONT_DIR).glob("font_*.c"):
        shutil.copy(font, tmp / ci.FONT_DIR / font.name)
    srcs = [ci.Source(ci.UI_DIR + name, text) for name, text in files.items()]
    return tmp, srcs


def ui(text, name="Screens8048.cpp"):
    tmp, srcs = ui_tree({name: text})
    try:
        return [v.rule for v in ci.check_ui(tmp, srcs)]
    finally:
        shutil.rmtree(tmp)


class UiRules(unittest.TestCase):
    def test_missing_glyph_in_label_literal(self):
        self.assertEqual(ui('void f() { a = ui8048::makeLabel(p, "Hi", &font_num_112, c); }'), ["ui-glyphs"])
        self.assertEqual(ui('void f() { a = ui8048::makeLabel(p, "12:30", &font_num_112, c); }'), [])

    def test_missing_glyph_in_later_set_text(self):
        code = 'void f() { clk = ui8048::makeLabel(p, "", &font_num_112, c); lv_label_set_text(clk, "~~"); }'
        self.assertEqual(ui(code), ["ui-glyphs"])

    def test_format_specifiers_are_not_glyphs(self):
        code = 'void f() { v = ui8048::makeLabel(p, "", &font_text_12, c); lv_label_set_text_fmt(v, "%.1fg %d%%", a, b); }'
        self.assertEqual(ui(code), [])

    def test_utf8_escapes_decode(self):
        self.assertEqual(ui('void f() { a = ui8048::makeLabel(p, "90\\xC2\\xB0", &font_text_12, c); }'), [])

    def test_click_and_long_press_on_one_object(self):
        code = """void f() {
    lv_obj_add_event_cb(btn, on, LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(btn, onLong, LV_EVENT_LONG_PRESSED_REPEAT, this);
    lv_obj_add_event_cb(other, on, LV_EVENT_CLICKED, this);
}"""
        self.assertEqual(ui(code), ["ui-click-longpress"])
        self.assertEqual(ui(code.replace("LV_EVENT_CLICKED, this);\n    lv_obj_add_event_cb(btn, onLong",
                                         "LV_EVENT_SHORT_CLICKED, this);\n    lv_obj_add_event_cb(btn, onLong")), [])

    def test_copy_rules(self):
        self.assertEqual(ui('const char *a = "Brew \U0001F525";'), ["ui-copy"])
        self.assertEqual(ui('const char *a = "01 — STATUS";'), ["ui-copy"])
        self.assertEqual(ui('const char *a = "LIVE";'), ["ui-copy"])
        self.assertEqual(ui('const char *a = "Brew · 36g …";'), [])

    def test_flex_end_on_content_sized_track(self):
        self.assertEqual(ui("void f() { r = ui8048::makeFlexRow(p, LV_SIZE_CONTENT, 40, LV_FLEX_ALIGN_END, X); }"),
                         ["ui-flex-end"])
        self.assertEqual(ui("void f() { r = ui8048::makeFlexRow(p, 264, 40, LV_FLEX_ALIGN_END, X); }"), [])
        self.assertEqual(ui("void f() {\n lv_obj_set_width(r, LV_SIZE_CONTENT);\n lv_obj_set_flex_align(r, LV_FLEX_ALIGN_END, A, B);\n}"),
                         ["ui-flex-end"])

    def test_fixed_colour_needs_reason(self):
        self.assertEqual(ui("void f() { lv_obj_set_style_bg_color(o, lv_color_hex(0x123456), 0); }"), ["ui-theme-color"])
        self.assertEqual(ui("void f() { set(o, lv_color_hex(0x000000)); // invariant-ok: ui-theme-color scrim\n}"), [])

    def test_icon_names_avoid_arduino_macros(self):
        self.assertEqual(ui('constexpr const char *WIFI_OFF = "\\xEE\\x81\\x81";', "Fonts8048.h"), ["ui-icon-name"])

    def test_unknown_font_is_reported_not_skipped(self):
        self.assertEqual(ui('void f() { a = ui8048::makeLabel(p, "x", &font_gone_12, c); }'), ["ui-unknown-font"])
        self.assertEqual({f for f, _ in ci.FALLBACK_TEXT} - set(ci.font_coverage(ROOT)), set())

    def test_page_temperature_does_not_follow_the_mode(self):
        self.assertEqual(ui("void f() { controller->setTargetTemp(93); }"), ["ui-temp-target"])
        self.assertEqual(ui("void f() { setTempForTarget(TempModalTarget::Brew, 93); }"), [])

    def test_lvgl_symbols_are_not_icons(self):
        self.assertEqual(ui("void f() { a = ui8048::makeLabel(p, LV_SYMBOL_OK, f, c); }"), ["ui-copy"])


class RepoRules(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.tmp)

    def test_hand_edited_or_unlisted_font_is_caught(self):
        (self.tmp / "scripts").mkdir()
        shutil.copy(ROOT / "scripts/gen_sunton8048_fonts.py", self.tmp / "scripts")
        shutil.copytree(ROOT / ci.FONT_DIR, self.tmp / ci.FONT_DIR)
        self.assertEqual(ci.check_fonts(self.tmp), [])
        f = self.tmp / ci.FONT_DIR / "font_num_72.c"
        f.write_text(f.read_text().replace("--size 72 -r 0x20", "--size 72 -r 0x21", 1))
        shutil.copy(f, f.with_name("font_num_99.c"))
        self.assertEqual([v.path.split("/")[-1] for v in ci.check_fonts(self.tmp)], ["font_num_72.c", "font_num_99.c"])

    def test_agent_text_must_not_name_missing_files_or_envs(self):
        subprocess.run(["git", "init", "-q", str(self.tmp)], check=True)
        (self.tmp / "platformio.ini").write_text("[env:controller]\n")
        (self.tmp / "AGENTS.md").write_text("See `docs/gone.md`.\npio run -e controller\npio run -e nope\n")
        self.assertEqual([(v.rule, v.line) for v in ci.check_repo(self.tmp)], [("agent-text-refs", 1), ("agent-text-refs", 3)])


class Wiring(unittest.TestCase):
    def test_every_build_env_runs_the_check(self):
        """Each extra_scripts block in platformio.ini runs the check, so `pio run` fails on a violation."""
        ini = (ROOT / "platformio.ini").read_text()
        blocks = ini.count("pre:scripts/auto_firmware_version.py")
        self.assertGreater(blocks, 0)
        self.assertEqual(ini.count("pre:scripts/check_invariants_pre.py"), blocks)

    def test_cli_exit_status(self):
        r = subprocess.run(["python3", str(ROOT / "scripts" / "check_invariants.py"), str(ROOT)], capture_output=True)
        self.assertEqual(r.returncode, 0, r.stderr)


if __name__ == "__main__":
    unittest.main()
