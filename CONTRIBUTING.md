# Contributing

Thanks for helping. This port has run on one machine so far. Getting it onto more machines depends on people with
other machines testing it and reporting back, so a careful report is as valuable as code.

- [Ways to help](#ways-to-help)
- [Report a machine](#report-a-machine)
- [Report a bug](#report-a-bug)
- [Contribute code](#contribute-code)
- [Safety rules for code](#safety-rules-for-code)
- [Pull requests](#pull-requests)
- [License of contributions](#license-of-contributions)

## Ways to help

| You have | You can |
|---|---|
| A Gaggiuino Gen3 machine other than a 230 V Gaggia Classic Pro | Convert it with the [flashing guide](docs/gaggiuino-conversion.md), run the [self-test](docs/gaggiuino-after-flashing.md), and open a **machine report**. Partial reports help too, for example a bench check without mains. |
| A converted machine | Report bugs with logs, pick up an issue labelled [needs testing](../../issues?q=is%3Aopen+label%3A%22needs+testing%22), and confirm or correct the guide. |
| C++ or web experience | Pick an issue labelled `help wanted`, or the larger open work: a screen layout made for 800×480. |

Questions about GaggiMate itself (profiles, the web interface, scales) are usually answered at
[gaggimate.eu](https://gaggimate.eu/). Please don't ask the GaggiMate or Gaggiuino projects about this port: neither of
them supports it.

## Report a machine

Open a [machine report](../../issues/new?template=machine_report.yml). It asks for:

- **The machine:** make and model, mains voltage and frequency, and anything non-standard (OPV, boiler, pump,
  dimmer, extra switches).
- **The Gaggiuino hardware:** PCB revision, the controller board, the screen variant, and any harness differences from
  Gaggiuino's wiring diagram.
- **What you checked:** the steps of the conversion guide you completed and what you saw.
- **Logs:** the controller log from the development build (`scripts/gaggiuino_tools.py <screen-ip> log --minutes 10
  --out controller.log`), and for a shot, the shot record from the web interface.

Remove your Wi-Fi names, IP addresses and anything else personal from logs before you attach them.

A machine moves to "tested" in the README once someone reports heating, pump, pressure, switches and a shot working on
it.

## Report a bug

Open a [bug report](../../issues/new?template=bug_report.yml) with the firmware version (in the web interface), which
controller build you run (development or service), your machine, what you did, what you expected and the controller
log around the problem.

**Safety problems come first.** If an output switched on when it shouldn't have, didn't switch off, or the boiler
overheated, unplug the machine, keep it unplugged, and open a bug report with the box "This affects mains safety"
ticked. Those issues are handled before anything else. Report them in public: other people running the same firmware
need to know.

## Contribute code

### Layout

| Path | What |
|---|---|
| `lib/Stm32EspCompat/` | STM32-only code: the ESP API shim and the Gaggiuino board support (`GaggiuinoSafety`, `GaggiuinoPsm`, `GaggiuinoOta`, `GaggiuinoPins.h`, …) |
| `lib/GaggiMateController/` | Shared controller code. Gaggiuino behaviour sits under `#ifdef ARDUINO_ARCH_STM32`; the ESP32 path stays as upstream |
| `src/controller/main.cpp` | Controller start-up: early safe-off, watchdog, option bytes, tasks |
| `src/display/drivers/Sunton8048*` | Screen driver for the Sunton 8048S043C |
| `src/display/plugins/GaggiuinoTools.*` | Wireless log and update routes on the screen |
| `scripts/gaggiuino_tools.py` | Host tool for those routes |
| `docs/gaggiuino-bring-up.md` | How the board support works, and every bench and machine result |
| `web/` | The web interface (Preact + Vite), shared with upstream GaggiMate |

### Build

```
pip install platformio
pio run -e controller-gaggiuino-dev
pio run -e display-sunton8048-gaggiuino
```

After a change to shared code, build all of these. The upstream targets must keep building, and their behaviour must
not change:

```
pio run -e controller-gaggiuino -e controller-gaggiuino-dev -e display-sunton8048-gaggiuino \
        -e display-sunton8048 -e controller -e display-sim-8048
```

The web interface is embedded at build time: run `scripts/build_webui.sh` (needs Node.js) for a real one. The
simulator (`pio run -e display-sim-8048 -t run`, needs SDL2) runs the screen UI and web interface on your computer
with a mocked controller.

### Style

- C/C++: `scripts/format.sh` (clang-format with the repository's `.clang-format`).
- Web: `npm run format` in `web/`.
- Comments say why, not what. Hardware facts that are not proven get an `// UNVERIFIED:` comment saying what would
  prove them.
- Commit messages follow [Conventional Commits](https://www.conventionalcommits.org/): `fix(gaggiuino): …`,
  `feat(display): …`, `docs: …`. The body explains why the change is needed.

### Keep the upstream diff small

Upstream GaggiMate is not tracked automatically, but upstream fixes may be taken over by hand. Put Gaggiuino
behaviour behind `ARDUINO_ARCH_STM32` or in Gaggiuino-specific files, not as edits spread through shared code.

## Safety rules for code

The controller switches 230 V: the boiler SSR on PA15, the pump triac gate on PA1 and the solenoid on PC13. Pull
requests that break these rules are not merged, whatever they fix:

- Never weaken safe-off, the output interlock or the watchdog to make something work.
- `scripts/check_invariants.py` passes. It runs before every build and checks, among others, that mains writes sit inside
  `coffee::Guard` behind the fault and generation checks, and that nothing blocks there. A line that needs an exception
  carries `// invariant-ok: <rule> <reason>`.
- No waiting mutexes or long loops on a control path (the heater, pump, sensor and supervisor tasks).
- Don't guess hardware facts (pins, polarities, chips, timings, calibration). Measure them, cite the source, or mark
  them `// UNVERIFIED:`.
- A change that affects output behaviour says how it was tested: bench without mains, a lamp as dummy load, or on a
  machine.

## Pull requests

1. Fork the repository and branch from `main`.
2. Keep a pull request to one topic.
3. Fill in the pull request template: what changed, why, how it was tested, and whether it touches mains outputs.
4. Include screenshots for UI changes and the relevant log for hardware changes.
5. Make sure the builds above pass. The `check` and `OTA test bench` workflows run on every pull request.

## License of contributions

This repository is licensed under [CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/), like
GaggiMate. By opening a pull request you agree that your contribution is published under the same license. There is no
separate contributor agreement.
