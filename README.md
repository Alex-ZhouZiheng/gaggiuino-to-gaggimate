<h1 align="center">GaggiMate for Gaggiuino Gen3</h1>

<p align="center">
  <b>English</b> · <a href="README.zh-CN.md">简体中文</a>
</p>

<p align="center">
  <b>Already built a Gaggiuino Gen3 machine? Run GaggiMate on it.</b><br />
  No new parts. No rewiring. Back up, flash two boards, brew.
</p>

<p align="center">
  <a href="../../releases"><img alt="Release" src="https://img.shields.io/github/v/release/Alex-ZhouZiheng/gaggiuino-to-gaggimate?include_prereleases&style=for-the-badge&label=release" /></a>
  <img alt="Hardware: Gaggiuino Gen3" src="https://img.shields.io/badge/hardware-Gaggiuino%20Gen3-2f81f7?style=for-the-badge" />
  <img alt="Hardware changes: none" src="https://img.shields.io/badge/hardware%20changes-none-2da44e?style=for-the-badge" />
  <a href="https://creativecommons.org/licenses/by-nc-sa/4.0/"><img alt="License: CC BY-NC-SA 4.0" src="https://img.shields.io/badge/license-CC%20BY--NC--SA%204.0-lightgrey?style=for-the-badge" /></a>
</p>

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/gaggiuino/how-it-connects-dark.svg" />
    <img alt="The machine, the Gaggiuino PCB v3.0 and the Sunton screen keep their original wiring and cable; only the two boards get new firmware" src="docs/assets/gaggiuino/how-it-connects-light.svg" width="860" />
  </picture>
</p>

This is an unofficial port of [GaggiMate](https://github.com/jniebuhr/gaggimate) to the electronics of a Gaggiuino Gen3
build: the **Gaggiuino PCB v3.0** controller with its STM32U585 board and the **ESP32-8048S043C** 4.3" touch
screen. **Everything you already installed stays exactly where it is**: the boards, the harness, the sensors and the
machine's wiring. You replace the firmware on the two boards, and that's the whole conversion.

## Why this is easy

| | |
|---|---|
| 🔩 **Keep every part** | Same controller board, same screen, same thermocouple, pressure transducer and harness. Nothing to buy. |
| 🔌 **No rewiring** | The screen talks to the controller over the cable that is already there. |
| ↩️ **Reversible** | Back up the Gaggiuino firmware first, and you can restore it whenever you like. |
| 📶 **Flash over USB once, then over Wi-Fi** | After the first flash, controller and screen updates and the controller's log go over Wi-Fi. The controller stays inside the machine, and a failed controller update rolls back by itself. |

## How to flash

With the machine unplugged from the mains:

1. **Controller**: in [STM32CubeProgrammer](https://www.st.com/en/development-tools/stm32cubeprog.html), back up the
   Gaggiuino firmware, then flash `gaggimate-gaggiuino-controller-dev.bin` from the [releases](../../releases).
2. **Screen**: open the [screen flasher](https://alex-zhouziheng.github.io/gaggiuino-to-gaggimate/) in Chrome or
   Edge, press **Save screen backup**, **Check screen**, then **Install GaggiMate**. Screens with a locked chip (often
   from approved Gaggiuino suppliers) cannot be converted; the check tells you.
3. **Put everything back as it was**, switch on and run the [self-test](docs/gaggiuino-after-flashing.md) from your
   computer. All checks passed: done.

Step by step, with every button: **[flashing guide](docs/gaggiuino-conversion.md)**.

## On the screen

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/gaggiuino/screens-800x480.png" />
    <img alt="Three screens of the native 800×480 landscape UI: the standby clock; the brew screen with the boiler gauge showing Heating, the pressure gauge, the Adaptive v3 profile curve, the scale row, 64 px temperature and target weight steppers and Flush/Brew buttons; a running shot at 6.9 bar with time, weight, pressure and flow readouts and live pressure, flow, boiler temperature and cup flow curves" src="docs/assets/gaggiuino/screens-800x480-light.png" width="860" />
  </picture>
</p>

Standby, the brew screen and a running shot on the 4.3" 800×480 panel. Built natively for the wide display with dark
and light themes, twin boiler and pressure gauges, live profile and shot charts, quick temperature adjustment, profile
management and on-screen Wi-Fi updates.

## It pulls real shots

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/gaggiuino/first-shot-dark.svg" />
    <img alt="First espresso on this port: pressure rises in prefill, decays while dripping, ramps to the 8.6 bar target and is held at 8.2 to 8.9 bar during a 26 second extraction; the cup reaches 35.8 g at 44.7 s" src="docs/assets/gaggiuino/first-shot-light.svg" width="860" />
  </picture>
</p>

The first espresso on a converted Gaggia Classic Pro, recorded by the screen. It used GaggiMate's own pressure and flow
profile engine, pump phase control locked to the mains zero crossing, and the original Gaggiuino pressure transducer.
The data is in [first-shot.csv](docs/assets/gaggiuino/first-shot.csv).

## Compatibility

| Part | Supported |
|---|---|
| Controller | Gaggiuino PCB v3.0 with the plug-in STM32U585 board (Black Pill) |
| Controller, in theory | Gaggiuino **PCB v4** with the STM32U585 soldered on: same chip as v3.0, so it should work in theory, but it is untested. |
| Screen | The 4.3" 800×480 Sunton **ESP32-8048S043C** with capacitive (GT911) touch, **if its chip is not locked**. Screens from an approved Gaggiuino supplier may have flash encryption or secure boot switched on and cannot be converted; the screen flasher checks this before it writes anything. Tested on one unlocked unit. The resistive variant (8048S043R), other sizes and the ESP32-P4 screens are not supported. |
| Harness, sensors | As in Gaggiuino's Gen3 wiring diagram, unchanged |

### Tested machines

| Machine | Mains | State | Report |
|---|---|---|---|
| Gaggia Classic Pro | 230 V / 50 Hz | Heating, pump, pressure profiles, switches, steam and espresso work. | [bring-up notes](docs/gaggiuino-bring-up.md#on-machine-results-2026-12-10) |
| **Your machine?** | | Every other machine Gaggiuino Gen3 runs on is untested | [Send a machine report](../../issues/new?template=machine_report.yml) |

## What you get

All of GaggiMate on your existing hardware:

- Brew profiles with pressure, flow, temperature and weight targets.
- Shot history, a web interface and Bluetooth scale support.
- Boiler PID control with thermocouple-fault and over-temperature shutdown.

See [gaggimate.eu](https://gaggimate.eu/) for how GaggiMate itself works.

Tested on mains so far:

- Boiler PID control, and pump phase control at 50 Hz.
- Pressure profiles.
- The brew and steam switches, the solenoid valve and the pressure sensor.
- The screen–controller link.
- Wireless log and updates.

> [!WARNING]
> **Early pre-release that switches mains voltage.** It has run on one machine (Gaggia Classic Pro, 230 V / 50 Hz)
> since December 2026. Keep the machine's thermostat and thermal fuse in place and don't leave it unattended while
> you commission it. Read [what is verified](docs/gaggiuino-after-flashing.md#status) first. You use it at your own risk.

## Contributing

This port has been tested on one machine, so **reports from other machines are the most useful contribution**, along
with bug reports with logs and code. [CONTRIBUTING.md](CONTRIBUTING.md) explains how to report a machine or a bug, how
to build and test, and the safety rules for code that switches mains.

## Building

```
pip install platformio
pio run -e controller-gaggiuino-dev        # controller, with the diagnostic log (recommended while commissioning)
pio run -e controller-gaggiuino            # controller, service build without logging
pio run -e display-sunton8048-gaggiuino    # screen
```

The screen's web interface is embedded at build time. Run `scripts/build_webui.sh` first (needs Node.js), or the build
embeds an empty placeholder.

| Environment | What |
|---|---|
| `controller-gaggiuino` | STM32U585 service build: no USB, logging off |
| `controller-gaggiuino-dev` | STM32U585 with USB-CDC log, zero-cross/gate diagnostics and wireless log forwarding |
| `display-sunton8048-gaggiuino` | Sunton screen with the controller link on its UART1 connector (GPIO17/18) |
| `display-sunton8048` | Sunton screen without the controller link (UI development) |
| `controller`, `display`, … | Upstream GaggiMate targets, unchanged |

## Documentation

- [Control roadmap (中文)](ROADMAP.md) covers pressure profiling fixes, logging and replay, and calibration.
- [docs/gaggiuino-conversion.md](docs/gaggiuino-conversion.md): flashing both boards.
- [docs/gaggiuino-after-flashing.md](docs/gaggiuino-after-flashing.md): the self-test, updates, going back to
  Gaggiuino, what has been tested.
- [docs/gaggiuino-bring-up.md](docs/gaggiuino-bring-up.md): how the Gaggiuino board support works (safe-off,
  watchdog, zero-cross and pump gate, pressure input, dual-bank updates) and the bench and on-machine results.
- [CONTRIBUTING.md](CONTRIBUTING.md): machine reports, bug reports, building and the safety rules for code.
- [README.upstream.md](README.upstream.md): the upstream GaggiMate README.

## Credits and license

GaggiMate is by [jniebuhr](https://github.com/jniebuhr) and its contributors; this repository keeps the full upstream
history. The Gaggiuino and Sunton hardware support was written for this port. Its hardware facts were established by
measuring the boards and from Gaggiuino's published wiring diagram, and cross-checked against how the original firmware
sets up the hardware.

This project is not affiliated with or endorsed by GaggiMate, Gaggiuino, Sunton or Gaggia. Questions about this port
belong in this repository's issues. Gaggiuino is a separate project, and this repository contains none of its firmware
or source code. Product names are used only to describe compatibility; Gaggia and the other names are trademarks of
their respective owners.

Like GaggiMate, this work is licensed under [CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/):
non-commercial use only, with attribution, and derivatives under the same license.
