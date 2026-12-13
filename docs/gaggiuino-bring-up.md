# Gaggiuino v3 controller bring-up

The target is the Gaggiuino PCB v3.0 with its STM32U585CI. Keep the mains supply disconnected throughout commissioning. Firmware first takes control of the outputs at Arduino setup. The board and its drivers determine what happens during power-up, reset and ROM DFU.

## Before first power

1. Isolate the loads. In STM32CubeProgrammer over USB DFU, identify the MCU and save the complete option-byte state, including OPTR, RDP, TrustZone, BOR, boot selection, watchdog and bank settings.
2. If PA15_PUPEN is enabled, change only that user bit, reload, reconnect and compare the entire readback to the saved settings. OPTR should equal the original value with bit 28 cleared. Preserve the before/after records for this board. Power-cycle after external provisioning.
3. On an unprovisioned board the application can perform that scoped change. It checks the full OPTR before reload and checks the expected word again after reload using a receipt in uninitialized SRAM. An OBL reset with the bit still set, an interrupted transaction, a missing/invalid receipt on OBL reset, a HAL error or a word mismatch leaves the outputs inhibited. Board error 7 is sent on the display error channel. Inspect the complete option bytes in CubeProgrammer before recovery. The development log also identifies the option fault.

## Control behavior and implementation decisions

| Plan section | Gaggiuino behavior |
| --- | --- |
| 1, 2, 8 | Setup masks interrupts, enables the GPIO clocks, preloads PA15, PA1 and PC13 low and sets push-pull outputs before starting the nominal 2 s IWDG. The IWDG start is wrapped in PWR clock enable and backup-domain access (DBP), closed again afterwards: on the U5, LSION sits in RCC->BDCR, which ignores writes while DBP is 0, and the generic U585 variant's SystemClock_Config never sets DBP. Without this, `IWatchdog.begin()` spins forever waiting for the LSI. The watchdog is not yet running at that point, so the board hangs silently, outputs off and USB still enumerated, because the core starts USB before `setup()`. Fatal paths reclaim PA1 from alternate-function output, stop TIM2, issue a barrier and reset. The five fault vectors use an emergency stack. Task creation, scheduler return, allocation, stack-overflow, RTOS assert, HAL error and software restart reach safe-off. |
| 3, 4 | PA0 falling edges qualify 50/60/100/120 edges/s over 12 consistent intervals within 5%. An initial one-second sleeping measurement never fires. PA0 AF2 TIM5_CH1 timestamps edges in hardware while EXTI0 services them at priority 4. Overcapture or service later than 250 µs revokes the command. Early glitches leave the reference intact. The driver enforces both 6 ms and 0.7 of the qualified period, loses qualification after gaps and requires a fresh command. PA1 AF1 TIM2_CH2 uses a 1 MHz counter, PWM2, CCR2=1 and one-pulse mode. An active pulse cannot be restarted by the ISR. The four CPS bands through 55, 80, 110 and above 110 select divider/width of 1/6000, 1/5000, 2/6000 and 2/5000 µs. A divided pair shares its modulation decision during continuous normal operation (including same-mode refreshes and positive duty updates); explicit stops, mode switches, faults, cadence loss and zero-duty outputs clear immediately without emitting a completion half-wave. |
| 5 | PRIMASK protects command admission, final generation checks and pin writes. Boot, timeout, thermal, option, update and stalled-task inhibits compose. Timeout recovery clears the timeout bit only. Explicit stops invalidate old work. The pump and heater tasks own the control calculations and apply pending settings. Invalid demands cannot energize the outputs. Same-mode positive closed-loop refreshes (`PRESSURE`/`FLOW`) keep the last committed duty and PSM residue/phase/fire state (an intentional narrowing of the earlier "clear on setpoint change" rule), while every command still advances the pump generation so stale calculations cannot commit; mode changes, revoked demands, explicit stops and low-pressure cutoffs (`< 0.2 bar`, excluding `FLOW` with `pressure == 0`) clear pulse state synchronously. On STM32, `DimmedPump` enables a `9 bar/s` filtered-setpoint slew-rate limit in `PressureController` (default off on ESP32); initial seeding, `reset()` (seeded from `min(_filteredPressureSensor, target)` when `target > 0`, or `_filteredPressureSensor` when `target == 0`, allowing true `0 bar` and preventing high residual line pressure from dragging low pre-infusion targets down slowly) and the `< 0.2 bar` low-pressure re-seed are exempt initialization events, and all subsequent normal steps are slew-limited. The wire protocol keeps its existing ping and command semantics. |
| 6 | The service target uses GM_LOG_LEVEL=0. The optional controller-gaggiuino-dev target enables USB CDC. Producers copy bounded records into an eight-entry queue with zero wait. Only the priority-0 drain formats the records and submits whole lines to the USB queue, at most one per 10 ms; a line that does not fit is dropped and counted, never cut. Once a second the pump task logs zero-cross and gate counters (see the implementation report). For commissioning without a display, the controller logs a `Bench:` line once a second: temperature and thermocouple error, pressure with its raw ADC count and volts, and the error code. It logs every switch change as it happens, and every 10 s the reset flags of the current boot and the option bytes. The log task also keeps a RAM snapshot at 0x200BF000 (`GaggiuinoBenchDiag.h`): boot count, task heartbeats, log-pipeline counters, USB CDC state and the last formatted line. After BOOT0 + NRST it can be read with `STM32_Programmer_CLI -c port=usb1 -u 0x200BF000 0x200 diag.bin` even when USB logging shows nothing; the ROM DFU bootloader refuses SRAM reads below 0x20008000. None of this is in the service build. USB command polling is disabled. |
| 7 | Only the priority-4 supervisor reloads IWDG during operation. Every 25 ms it checks completed-task heartbeats. Initial limits are 100 ms for heater and pump, 750 ms for controller and thermocouple, and 350 ms for the ADC task when configured. Boot progress advances at bounded phases and completed scale samples, with a 1600 ms deadline. Startup inhibit stays set until initialized tasks have reported. A missing or failed thermocouple is not a stall: the thermocouple task reports it through the thermal shutdown path (display error), and the heater refuses stale data. A stale required task forces physical off before reload stops. |
| 9, 10 | The timer dispatcher marks a callback running under its mutex and clears that state after return. Armed or running deletion returns INVALID_STATE. Unknown and null handles return INVALID_ARG. The legacy delay-until shim retains its scheduling behavior and callers ignore the approximate return value. |
| 11 | I2C1 PB7/PB6 runs at 100 kHz. The ADS1015 at 0x48 continuously converts AIN0 at gain 0, rate code 4, comparator disabled. Polling is 250 Hz, conversion units are 0.003 V per signed native count and the nominal curve is (counts − 166)/111.11 bar. Readings below 0.25 V (open or grounded sensor) or above 5.25 V (beyond the 5 V supply; over-range up to there clamps to full scale), bus errors and a 100 ms data deadline invalidate pressure; 0.25–0.5 V reads as 0 bar and 4.5–5.25 V as full scale. Losing a valid pressure sample stream stops the current pump command once. A fresh manual-power command remains available, while pressure and flow require a fresh valid stream. Raw thermocouple overtemperature is checked before filtering. A failed temperature sample invalidates the heat command. |
| 13 | Two equal 100 ms samples confirm a switch transition. A boot-held switch needs a confirmed release before it can report a press. |

The startup object defines weak exception aliases in the same object as its vectors. The link uses both GNU ld `--wrap` for external references and `--defsym` for those vector relocations. The STM32duino timer convenience layer is disabled on Gaggiuino to reserve TIM2 and TIM5. The installed U585 pin map supplies both timer alternate functions.

The display sends its saved pressure scale on connection, including the generic 16 bar default. The current frame cannot distinguish deliberate 16 bar calibration from that default. The Gaggiuino build ignores exactly 16, starts at 12 and accepts other finite positive calibration values through 20 bar. Validate deliberate changes against a gauge. Closed-loop pressure commands are bounded by the selected scale and the pressure controller's 15 bar ceiling. The 12 mL/s flow ceiling is a commissioning limit. An absent ADC at startup leaves manual power available. A responsive ADC reporting a fault and an ADC task that stops executing have different consequences. A stalled task also trips supervision.

## Software verification

PlatformIO builds used the project's selected frameworks and dependencies in an external workspace. Flash and static RAM below are PlatformIO's byte counts.

| Environment | Result | Flash | Static RAM |
| --- | --- | ---: | ---: |
| controller-gaggiuino | Passed | 139,781 | 32,785 |
| controller | Passed | 735,313 | 61,812 |
| display-sunton8048 | Passed | 3,961,449 | 95,396 |
| display-sim-8048 | Passed | Host executable | 858,824 bytes data + BSS |
| controller-gaggiuino-dev | Passed | 164,581 | 36,569 |

GNU size reports 3,514,416 bytes of text, 833,360 bytes of data and 25,464 bytes of BSS for the simulator. The Sunton link was repeated in its own build directory after PlatformIO removed a shared temporary build directory during a parallel run. The isolated build completed. The simulator linker emitted a GNU-stack warning for its embedded web assembly object.

The service ELF was checked with the installed GNU Arm nm and objdump tools.

- Exception vector entries 2 through 6 (NMI, HardFault, MemManage, BusFault and UsageFault) each contain Thumb address 0x08009ef9. Each wrapper symbol resolves to the common emergency entry at 0x08009ef8.
- The first function called by setup is gm_outputs_off. The next is IWatchdog::begin after reading RCC reset flags. The option receipt is at 0x2000800c, outside cleared BSS and before the heap.
- All 12 branch sites for millisecond delay target __wrap_delay. The core delay symbol is absent. The service image also has no SerialUSB symbol.
- TIM2 and TIM5 interrupt vectors resolve to Default_Handler at 0x08013038. The timer-base loads in executable code are confined to GaggiuinoPsm::begin, edge, poll and coffee::gateOff. The ELF contains no Arduino HardwareTimer methods, HAL timer-start routines or banoz PSM symbols.

Temporary host harnesses exercised the implementation against simulated registers, a clock and task primitives. All passed.

- PSM qualification, timer rollover, both dividers, both widths, early ringing, non-extension, stop, missing and late edges, and rejection of an old generation across all four frequencies.
- A paused maximum-duty computation resumed after zero and after fresh manual demand. Late PID, tune and valve commits were rejected at generation changes. Invalid pump and closed-loop commands were rejected while fresh manual power remained usable.
- Scoped option programming, readback mismatch, OBL reset-loop prevention, missing receipt, and program/unlock failure.
- All five individual task heartbeat gaps, unsigned tick rollover and a stalled boot phase.
- Armed and running timer deletion, including self-delete, rearm, stop, callback completion and unknown handles.
- Deferred mixed-type formatting with a transient source string and boot-held, bouncing and two-sample switch transitions.

The remaining acceptance work is the isolated electrical and fault-injection bench sequence above.

## Wireless maintenance

Once the controller sits in the machine there is no USB host. Everything below goes over Wi-Fi to the display, which
relays it over the J1 link. It needs `display-sunton8048-gaggiuino` on the screen; the routes live in
`src/display/plugins/GaggiuinoTools.*`. `scripts/gaggiuino_tools.py` drives them.

| Route | What it does |
|---|---|
| `GET /api/controller-log?from=N` | The controller's log. Only the development build forwards it: each rendered line also goes out on `UartTransport::CHANNEL_LOG`, sent with `trySendOn`, which never waits on the TX lock and keeps 512 bytes of the TX buffer for protocol and OTA frames. The display keeps the last 64 KiB. |
| `POST /api/controller-ota` | The raw controller `firmware.bin`. The display stores it in LittleFS, then streams it with the existing UART OTA protocol (`UartOta.h`). |
| `POST /api/display-ota` | The raw display `firmware.bin`, written to the other app slot; the display restarts into it. |

Controller update (`lib/Stm32EspCompat/src/GaggiuinoOta.*`, `Update.h`):
- `BEGIN` stops all outputs (`Fault::Update`, latched until the next reset).
- The image is written to the inactive bank, which always sits at 0x08100000. Pages are erased as the writes reach them.
- `END` checks the programmed flash, not the received bytes: MD5 against the value the display sent, and a plausible
  vector table. Only then is `FLASH_OPTR.SWAP_BANK` toggled. The restart reloads the option bytes, and the new image
  runs from 0x08000000. The previous image stays in the other bank.
- The handoff across the option-byte reload is kept in TAMP backup registers 0–3. These survive system and OBL resets
  but not a power loss. `configureOptions()` accepts that OBL reset only when OPTR equals the recorded value.
- The new image runs on trial. It is kept (`confirm()`) after 60 s with the display connected and no Boot or Stalled
  fault. An IWDG, WWDG or software reset before that swaps back to the previous bank.
- Limits: the rollback check runs in the new image's `setup()`, so an image that faults before `setup()` (in a global
  constructor) cannot roll itself back; recover with USB DFU. A power loss during the trial keeps the new image.
  After a DFU flash during a trial, a crash before confirmation swaps to the other bank.

## Bench results (2026-12-09)

These results come from the bare controller board on USB power only: mains disconnected and nothing connected to J1–J13. The tools were a multimeter and the dev build's log. Before the first upload, the factory flash and option bytes were backed up over DFU. The board shipped with Gaggiuino build 8271e21, with RDP 0xAA, TZEN 0 and PA15_PUPEN 0.

| Check | Result |
| --- | --- |
| First upload | The board hung in `IWatchdog.begin()` with the watchdog not running; fixed by the backup-domain access described in section 1, 2, 8. The SRAM snapshot located the hang. |
| Boot and watchdog | The board was captured for 30 minutes across 12 boots. Every boot's reset cause was NRST, DFU or a supply dip while probing; no boot was a watchdog reset. The longest uninterrupted run was 587 s. Faults went 0x1 → 0x4 → 0x6 within about 20 s of each boot (Boot, then Thermal with no thermocouple, then Timeout with no display). |
| Option bytes | OPTR 0x0FEFF8AA; verification passed. |
| Thermocouple absent | The thermocouple fault is reported, error 4 latches and the board does not reset. |
| Zero cross | With no mains, `edges=0` and the gate stays unqualified and unauthorized. One press of the Black Pill KEY produced one captured edge with 1 µs ISR latency and no gate activity, so KEY is wired to PA0 and must never be pressed with mains connected. |
| Outputs before firmware | With NRST held, PA15 read 0.4 mV and PA1 9.7 mV. In DFU, PA15 read about 0 and PA1 0–25 mV (floating). Boiler and pump therefore stay off in reset and DFU. With NRST held, PC13 sits at about 0.5 V and the Black Pill C13 LED (between 3V3 and PC13) is lit, so the carrier sinks that current; whether the valve SSR gets drive is still open. |
| Pressure, no sensor | The reading was about 0.61 V and counted as valid; see [#15](https://github.com/Alex-ZhouZiheng/gaggiuino-to-gaggimate/issues/15). |
| Screen link | The link uses `display-sunton8048-gaggiuino` on GPIO17 (TX) / GPIO18 (RX), on the screen's "UART1" connector, as the official wiring diagram shows (J1 RX ← IO17, J1 TX → IO18). The 1.25 mm UART0 connector supplies only 5 V and GND, and the screen was powered from J1 off the controller's USB. The link came up: Timeout never set, display settings reached the heater, and the screen showed the latched temperature error. |

## On-machine results (2026-12-10)

The boards were installed in a Gaggia Classic Pro (230 V, 50 Hz) on the original Gaggiuino harness, running
`controller-gaggiuino-dev` and `display-sunton8048-gaggiuino`. The log was read over Wi-Fi.

| Check | Result |
| --- | --- |
| Zero cross | Qualified within a second of power-up: 99–100 edges/s, period 10.06–10.10 ms (mains about 49.6 Hz), ISR latency 2 µs, no early, ringing or lost edges, including during pump operation. |
| Boiler | At full demand the boiler heated about 1.3 °C/s. When the setpoint fell below the water temperature the output went to 0 at once; overshoot about 2 °C. |
| Pump | A first shot stopped after about 2.6 s at about 12 bar: readings above the old 4.75 V limit counted as a sensor fault and revoked the pump command. The limit is now 5.25 V (section 11). Afterwards the pump ran a full 15 s at 100 % against a puck, gate fired every half cycle, peak reading 4.88 V (about 13.1 bar, the OPV). |
| Pressure zero | After venting, idle read 0.15–0.22 bar. With the valve shut, the sealed pump-to-boiler line rises with boiler temperature (4.3 → 6.5 bar before a shot, 8.4 → 11.5 bar while reheating after one). That is line pressure, not offset. |
| Switches | Brew starts and stops a shot; steam enters and leaves steam mode. A full steaming was tested afterwards. The machine has no hot-water switch; that input stayed idle. |
| Espresso | Upstream profile "Adaptive v3": 35.8 g in 44.7 s, ended on the scale target. The 8.6 bar extraction target held at 8.2–8.9 bar for 26 s. Boiler 92.8 °C at the start, 86.0 °C lowest during the shot. |
| Wireless maintenance | Controller update of 174 KB in about 7 s; bank swap, trial and confirmation at 60 s. A test image that faults 15 s after boot (`-DGM_OTA_CRASH_TEST`) rolled back to the previous image by itself. |
| Faults | No controller fault or reset during the session apart from deliberate power cycles. |

## Files changed

Paths under `lib/GaggiMateController/src/peripherals/` are abbreviated below. This list describes the controller-fix edits on top of the existing port.

| File | Purpose |
| --- | --- |
| platformio.ini | Select service/development logging, reserve timers, exclude PSM on STM32 and bind fault and task-creation symbols. |
| src/controller/main.cpp | Sequence early-off, IWDG, options, supervisor and control tasks. |
| lib/Stm32EspCompat/src/GaggiuinoPins.h | Define Gaggiuino actuator mappings and direct boiler-off. |
| lib/Stm32EspCompat/src/GaggiuinoSafety.h | Declare the interrupt guard, fault mask, generations and supervision API. |
| lib/Stm32EspCompat/src/GaggiuinoSafety.cpp | Implement register-level safe-off, option verification, exception reset and supervision. |
| lib/Stm32EspCompat/src/GaggiuinoPsm.h | Define initialized PSM state and command interfaces. |
| lib/Stm32EspCompat/src/GaggiuinoPsm.cpp | Qualify captured edges and produce hardware-bounded pump pulses. |
| lib/Stm32EspCompat/src/GaggiuinoLog.h | Capture typed log arguments and transient strings for deferred formatting. |
| lib/Stm32EspCompat/src/GaggiuinoBenchDiag.h | Development build: RAM snapshot at 0x200BF000 readable over DFU. |
| lib/Stm32EspCompat/src/GaggiuinoOta.h, GaggiuinoOta.cpp | Dual-bank controller update: inactive-bank writes, MD5 and vector checks, SWAP_BANK handoff, trial and rollback. |
| lib/Stm32EspCompat/src/Update.h | ESP32 Update API on the U585, backed by GaggiuinoOta. |
| lib/NanoPbComm/src/uart/UartTransport.* | Add `CHANNEL_LOG` and the non-blocking `trySendOn`. |
| lib/NanoPbComm/src/GaggiMateServer.h, GaggiMateClient.* | Send controller log lines; receive them on the display. |
| src/display/plugins/GaggiuinoTools.* | Display routes for the controller log, controller update and display update (GM_GAGGIUINO_TOOLS). |
| scripts/gaggiuino_tools.py | Host tool: follow the controller log, push controller or display firmware. |
| lib/Stm32EspCompat/src/EspCompat.cpp | Implement lossy logging, safe restart/task failure, delay wrapping and timer lifetime checks. |
| lib/Stm32EspCompat/src/gm_esp_compat.h | Route HAL failures and development log macros, remove the old PSM interrupt overload. |
| lib/Stm32EspCompat/src/esp_timer.h | Document callback argument and handle lifetime. |
| lib/Stm32EspCompat/src/freertos/FreeRTOS.h | Document the unreliable legacy delay-until return. |
| lib/GaggiMateController/src/ControllerConfig.h | Use shared board constants for the actuators and zero-cross input. |
| lib/GaggiMateController/src/GaggiMateController.h | Declare reason-aware Gaggiuino shutdown. |
| lib/GaggiMateController/src/GaggiMateController.cpp | Guard command admission, fault recovery, boot progress and service-console access. |
| ADSAdc.h | Select the chip type, volts per count and bus clock. |
| ADSAdc.cpp | Configure fixed-channel continuous conversion and report reads, faults and ADC heartbeat. |
| PressureSensor.h | Define the Gaggiuino board scale and validity interface. |
| PressureSensor.cpp | Implement calibrated counts, voltage limits and synchronized freshness/calibration changes. |
| DimmedPump.h | Select the driver and declare pump demand and published telemetry. |
| DimmedPump.cpp | Authorize pump modes, isolate controller calculations and guard final duty publication. |
| Heater.h | Declare pending PID/tune configuration and generation state. |
| Heater.cpp | Guard boiler output, run owner-task changes and supervise autotune waits. |
| TemperatureSensor.h | Expose a raw safety-temperature read on STM32. |
| Max31855Thermocouple.h | Store fresh raw and filtered temperature state. |
| Max31855Thermocouple.cpp | Validate acquisition, invalidate heat commands and report thermal progress. |
| SimpleRelay.cpp | Guard PC13 setup and writes. |
| DigitalInput.h | Track whether a boot-held input has been released. |
| DigitalInput.cpp | Confirm two samples and suppress a boot-held press. |
| HardwareScale.cpp | Advance boot progress on completed warm-up and initial tare samples. |
| docs/gaggiuino-bring-up.md | Record implementation decisions, software verification and isolated bench acceptance. |
