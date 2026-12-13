# GaggiMate → Gaggiuino port

This fork ports GaggiMate to the Gaggiuino Gen3 hardware:
- **Controller:** Gaggiuino PCB v3.0, STM32U585CI, running the GaggiMate controller firmware.
- **Display:** Sunton ESP32-8048S043C, 800×480 RGB with GT911 touch, running the GaggiMate display firmware.
- **Link:** the two talk over the J1 UART with GaggiMate's NanoPbComm framing (COBS + CRC16, 460800 8N1).

Work happens on `main`, published as github.com/Alex-ZhouZiheng/gaggiuino-to-gaggimate (remote `origin`). Upstream GaggiMate (`jniebuhr/gaggimate`) is no longer tracked: local `master` is the upstream state the port started from. Releases: `scripts/release_gaggiuino.sh <tag>`; the screen's built-in updater reads this repository's releases.

## Safety first

The Gaggiuino board switches 230 V loads: the boiler SSR on PA15, the pump triac gate on PA1 (MOC3021 random-phase opto plus a triac), and the solenoid on PC13 (AQH2213 zero-cross SSR).
- Never weaken safe-off, the output interlock or the watchdog to make something work.
- Never guess original-hardware facts (pins, polarities, chips, timings, calibration). Settle them from `~/gaggimate/research/` or by reverse-engineering the original firmware with rea, target `~/gaggimate/research/firmware/performance-pcb-pca (4).bin`. Anything still unproven gets an `// UNVERIFIED:` comment.
- USB-serial logging is development-only. In service the board sits inside the machine with no USB host attached.
- The user has no oscilloscope. Bench checks rely on a multimeter, the dev build's diagnostic log, a lamp as dummy load and, optionally, a cheap logic analyzer on 3.3 V signals.

## Build

```
source ~/.venvs/pio/bin/activate
pio run -e <env>
```

| Env | What |
|---|---|
| `controller-gaggiuino` | U585 service build: no USB, logging off |
| `controller-gaggiuino-dev` | U585 with USB-CDC log, including once-a-second zero-cross/gate diagnostics |
| `display-sunton8048` | Sunton screen, UART0 log through the CH340C, controller link off |
| `display-sunton8048-gaggiuino` | Sunton screen with the J1 link on GPIO17/18 (the board's "UART1" connector); UART0 log through the CH340C stays on |
| `controller`, `display-sim-8048` | Upstream ESP32 controller and the SDL simulator. Both must keep building, and ESP32 behaviour must not change |

After any shared-code change, build all of these. Upload the U585 over USB DFU with STM32CubeProgrammer, address 0x08000000. The dev build is for bench work only.

## Where things are

- `lib/Stm32EspCompat/` — STM32-only code:
  - an ESP API shim (FreeRTOS include paths, esp_log, esp_timer, Wire1 …);
  - `GaggiuinoPins.h`, the only definition of the mains pins;
  - `GaggiuinoSafety.*`: safe-off, `coffee::Guard` (PRIMASK), fault latch and per-actuator generations, PA15_PUPEN option byte, supervisor/IWDG, fault vectors;
  - `GaggiuinoPsm.*`: pump gate as a TIM2_CH2 one-pulse, PA0 captured by TIM5, cadence qualification;
  - `GaggiuinoLog.h`: lossy log queue.
- `lib/GaggiMateController/` — shared controller code. Gaggiuino behaviour sits under `#ifdef ARDUINO_ARCH_STM32`, with the ESP32 path left as upstream.
- `src/display/drivers/Sunton8048*` — the screen driver.
- `src/display/ui/sunton8048/` — the native 800×480 landscape LVGL UI. Read `.agents/skills/sunton8048-ui/SKILL.md` (and its `references/pitfalls.md`) before modifying UI screens, charts, fonts, or touch controls.
- `boards/gaggiuino_u585.json`, `boards/Sunton-8048S043C.json` — board definitions.
- `docs/gaggiuino-bring-up.md` — bring-up procedure and implementation decisions.
- `~/gaggimate/research/` — **not in git** (excluded through `.git/info/exclude`; never commit it). It lives only in the main checkout, so use this absolute path from any worktree. It holds the reverse-engineering context:
  - `PROJECT_BRIEF.md`, the project overview and work packages;
  - `firmware-analysis/coffeehat-interface-verification/REPORT.md`, the original firmware's hardware interfaces with evidence addresses;
  - `firmware-analysis/coffeehat-fix-plan/`, with the merged fix plan and `IMPLEMENTATION_REPORT.md` (review findings, tests, the open `UNVERIFIED` items, bench steps);
  - `firmware/`, with the original controller and screen images and the wiring diagram;
  - `architecture-analysis/`, `screen-analysis/` and `gaggiuino-reconstructed/`.
- Ghidra and its projects stay on `D:\gaggiuino`. They are not needed for development.

## Conventions

- Keep Gaggiuino changes behind `ARDUINO_ARCH_STM32` or in Gaggiuino-specific files, so the upstream diff stays small.
- Every write to a mains output checks the fault latch and the actuator's generation inside `coffee::Guard`. Never write those pins any other way.
- No blocking calls on control paths: no `Serial.write`, no waiting mutexes, no `delay` inside a `Guard`.
- Delegate work to other agents with the agent-cast skill. Work that edits code goes through its `work` scene, which gives the agent an isolated copy; check its changes before taking them. Codex uses `--model gpt-6.3-astra --effort medium`; Antigravity uses `--model gemini-4-neon-medium --effort medium`.
- Commit only when asked. Commits end with the session's attribution lines.
