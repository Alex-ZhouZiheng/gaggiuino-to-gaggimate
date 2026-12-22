# Gaggiuino Per-Cycle Control Log (Dev Build)

Development-only per-cycle pump control telemetry for the STM32U585 Gaggiuino controller. The pump task writes a fixed 52-byte record to a lock-free RAM ring buffer (`1024` records ≈ 52 KB) on every control cycle, and the low-priority log task streams batches of up to 8 records over the existing display UART log channel (`remoteSink` → display `/api/controller-log`) while a brew or activity window is open.

The service build (`controller-gaggiuino`) and the ESP32 controller (`controller`) compile out all control-log and timing code.

## 1. Build Environments

| Environment | `GM_CONTROL_LOG` | `GM_CONTROL_TIMING` | Purpose |
|---|---:|---:|---|
| `controller-gaggiuino-dev` | `1` | `1` | Full per-cycle `@C2`/`@CE1` streaming + 10 s `CTRL timing` stats |
| `controller-gaggiuino-dev-nolog` | `0` | `1` | Control-group build with per-cycle logging disabled, keeping 10 s `CTRL timing` stats |
| `controller-gaggiuino` | `0` | `0` | Service build (no USB, no logging, no timing) |

```bash
source ~/.venvs/pio/bin/activate
pio run -e controller-gaggiuino-dev
pio run -e controller-gaggiuino-dev-nolog
```

## 2. Flashing

When the machine is idle (no brew or heating active) and the Sunton display runs `display-sunton8048-gaggiuino`, flash over Wi-Fi via the display proxy:

```bash
python3 scripts/gaggiuino_tools.py HOST ota-controller \
    .pio/build/controller-gaggiuino-dev/firmware.bin
```

Wait for the controller to reconnect and pass its 60-second trial confirmation before starting a shot. (USB DFU to `0x08000000` also works as usual.)

## 3. Capturing and Analyzing Logs

The PC tool uses only the Python 3 standard library.

### Live capture over Wi-Fi (`follow`)

Start `follow` **before** pulling the shot (the display's 64 KB log ring holds only a few seconds of traffic):

```bash
python3 scripts/gaggiuino_control_log.py follow HOST \
    --raw shot1.log --csv shot1.csv --poll 0.5
```

Useful options:
- `--poll 0.5`: poll interval in seconds (16 KB full responses immediately re-poll without sleeping).
- `--minutes N`: stop automatically after `N` minutes.
- `--until-end`: stop automatically after a window that started during this capture closes (`@CE1`).
- `--from-start`: read existing buffered log lines from the display instead of seeking to the live tail first (default is live tail only).
- Press `Ctrl+C` at any time to flush `--csv` and print the summary.

### Offline decode and summary

```bash
python3 scripts/gaggiuino_control_log.py decode shot1.log --csv shot1.csv
python3 scripts/gaggiuino_control_log.py summary shot1.csv
```

## 4. Reading `summary` Output

| Metric | Meaning |
|---|---|
| `Records` | Number of unique decoded control cycles (deduplicated by `(session, boot_id, seq)`). |
| `Sample age (window mean / newest)` | Nearest-rank P50 / P99 and max of `sample_age_us` and `newest_age_us` over rows with `sample_age_valid=1`. `N/A` for logs from firmware that sent `@C1`. |
| `Seq gaps` | Missing sequence numbers inside contiguous `(session, window)` streams (handles `uint32` wrap; idle time between windows is not a gap). |
| `CRC errors` | `@C1` / `@C2` / `@CE1` lines that failed CRC-32/ISO-HDLC validation (`N/A` when summarizing a CSV alone). |
| `Ring lostTotal` | Cumulative cycles dropped by the pump task because the 1024-entry RAM ring was full. |
| `Sink drops` | `@C2` / `@CE1` lines dropped because `remoteSink` was unset or the UART TX buffer had no room (sampled live when each `@CE1` is encoded). |
| `HTTP lost` | `X-Log-Lost` / cursor-reset discontinuity events recorded during `follow` (also parsed from raw logs during `decode`). |
| `Ring highWater` | Peak occupancy of the 1024-entry RAM ring (from `@CE1`). |
| `Windows` | Per-window record count, sequence range, internal gaps, head/tail missing counts (against `@CE1` `firstSeq`..`lastSeq`), and completeness (`incomplete` when `@CE1` is absent). |
| `Cycle interval (P50 / P99 / Max)` | Nearest-rank percentiles and max of `elapsed_ms` across non-zero intervals. |
| `Max |targetDerivative| (excl. reset)` | Largest `|targetDerivative|` on `UPDATED=1, RESET=0` cycles (checks the 9 bar/s slew-rate cap). |
| `Longest non-firing (req > 0)` | Longest continuous duration where row `n-1` had `requested_power > 0` and contiguous row `n` had `counters_valid=1, fired=0`. |
| `Mode segments` | Contiguous runs of `POWER`, `PRESSURE`, or `FLOW` (split on session/window/gap boundaries): sample count `N`, duration, `RawMAE` (`|pressure_ctrl - target_pressure|`), `FiltMAE` (`|pressure_ctrl - filtered_target|`), mean `requested_power`, cumulative `Fire% = 100 * fired / (fired + skipped)` (interval `n` attributed to row `n-1`), and `F/S/B` totals (`fired/skipped/busy`). |
| `RESET events` | For each cycle with `RESET=1`: `prev_pCtrl` (last contiguous filtered pressure before reset, or `unavailable` across gaps/boundaries), `first_filtTgt` (seeded setpoint after reset), and up to 5 contiguous following cycles' `filtTgt`, `pCtrl`, and `req`. |

Every 10 seconds, both dev builds also emit a plain text line via `ESP_LOGI`:

```text
I (...) CTRL: timing n=600 p50=17000 p99=17400 max=18100 late=0 lost=0
```

Values are integers in microseconds (0.1 ms histogram resolution over 0–40 ms; `late` counts intervals exceeding `planned + 2000 us`; `lost` is ring-buffer drops).

## 5. Wire and Record Format

### `ControlRecordV2` (52 bytes, little-endian)

| Offset | Field | Type | Description |
|---:|---|---|---|
| 0 | `timeUs` | `u32` | Low 32 bits of 64-bit monotonic cycle start time (µs) |
| 4 | `seq` | `u32` | Monotonic counter incremented on every `DimmedPump::loop()` entry |
| 8 | `elapsedUs` | `u16` | Time since previous cycle start (µs, saturated at 65535; 0 on first cycle) |
| 10 | `sampleTimeUs` | `u16` | `_pressureSensor->getSampleTime()` in µs (saturated at 65535) |
| 12 | `pressureAvg` | `f32` | `_currentPressure` (bar) |
| 16 | `pressureCtrl` | `f32` | Controller internal filtered pressure (`getFilteredPressureSensor()`, bar) |
| 20 | `targetPressure` | `f32` | `demand.pressure` (bar) |
| 24 | `targetFlow` | `f32` | `demand.flow` (mL/s) |
| 28 | `filteredTarget` | `f32` | `getFilteredSetpoint()` (bar) |
| 32 | `targetDerivative` | `f32` | `getFilteredSetpointDerivative()` (bar/s) |
| 36 | `requestedPower` | `f32` | `demand.power` in POWER mode, else `_controllerPower`; quiet NaN if `update()` did not run |
| 40 | `mode` | `u8` | `0=POWER`, `1=PRESSURE`, `2=FLOW` |
| 41 | `duty` | `u8` | PSM duty at end of cycle, rounded to a whole percent (0–100); the PSM itself works in 0.1 % steps |
| 42 | `fired` | `u8` | PSM gate pulses launched since previous cycle (saturated at 255) |
| 43 | `skipped` | `u8` | PSM `advance()` skips since previous cycle (saturated at 255) |
| 44 | `busy` | `u8` | Previous pulse still active events since previous cycle (saturated at 255) |
| 45 | `reason` | `u8` | `0=APPLIED`, `1=FAULT`, `2=STALE_TOKEN`, `3=INVALID_PRESSURE`, `4=INVALID_POWER`, `5=PSM_REJECTED` |
| 46 | `flags` | `u16` | Bitmask: `0=FRESH`, `1=PRESSURE_VALID`, `2=RESET`, `3=TARE`, `4=UPDATED`, `5=COMMITTED`, `6=TOKEN_MISMATCH`, `7=FAULT_ACTIVE`, `8=PSM_QUALIFIED`, `9=PSM_AUTHORIZED`, `10=VALVE_OPEN`, `11=COUNTERS_VALID`, `12=SAMPLE_TIME_VALID`, `13=CONFIG_CHANGED`, `14=COUNTER_SATURATED`, `15=SAMPLE_AGE_VALID` |
| 48 | `sampleAgeUs` | `u16` | Age of `pressureAvg` when `consumeAverage()` handed it out: that moment minus the mean timestamp of the readings in the averaged window (µs, saturated at 65535). A cycle without fresh readings reports the last window's growing age. |
| 50 | `newestAgeUs` | `u16` | Age of the newest valid ADC reading at the same moment (µs, saturated at 65535). |

Readings are stamped when the I2C read of the ADS1015 returns. The converter runs continuously at 1600 SPS, so a reading's conversion finished up to 625 µs before its stamp; add that when comparing with the pump's hydraulics. The PC tool still decodes the 48-byte `ControlRecordV1` (the same layout without the last two fields) from `@C1` frames of older firmware and leaves the age columns empty.

In the decoded CSV, `session`, `window`, `window_first_seq`, `window_last_seq`, and `window_complete` preserve session and window boundaries so `summary CSV` reproduces window head/tail missing counts and completeness; `interval_duty` holds the previous contiguous row's `duty` to align with the current row's `fired`/`skipped`/`busy` window.

### Frame formats

- **Data frame `@C2 <base64>`**: `u8 version(=2)`, `u8 count(1..8)`, `u16 reserved(=0)`, `u32 bootId`, `u32 lostTotal`, `count * 52` record bytes, `u32 CRC-32/ISO-HDLC`. Max 8 records = 432 B binary → 576 base64 chars → 581 B with `@C2 ` and `\n` (well within `UartTransport::MAX_DATAGRAM = 1040`). Older firmware sent `@C1` with `version(=1)` and 48-byte records.
- **Window-end frame `@CE1 <base64>`**: `u8 version(=1)`, `u8 reserved0(=0)`, `u16 reserved1(=0)`, `u32 bootId`, `u32 firstSeq`, `u32 lastSeq`, `u32 lostTotal`, `u32 sinkDropTotal`, `u32 ringHighWater`, `u32 CRC-32/ISO-HDLC`. Sent twice when a capture window closes after 2 s of inactivity (deduplicated by the PC tool).

## 6. Known Limitations

- **Display Wi-Fi only (no USB CDC)**: STM32duino's USB CDC TX queue is 128 bytes (`64 × 2`), so batched `@C2` lines are sent exclusively to `remoteSink` (UART → display → `/api/controller-log`). Normal `ESP_LOG*` lines still go to both USB and display.
- **No retries on sink failure**: If `remoteSink` is unset or the UART TX buffer is full, the line is dropped and counted in `sinkDropTotal`; gaps are detected via `seq`.
- **Ring full drops newest**: When the 1024-entry RAM ring is full (~17 s at 60 Hz without export), new records are dropped and `lostTotal` is incremented; queued older records are preserved.
- **`fired` is software gate-launch count**: `fired` counts TIM2 one-pulse launches, not physical pump water delivery.
- **`sampleTimeUs` is not ADC sample age**: It reflects `PressureSensor::getSampleTime()` (interval between consecutive consumed average windows). The ages are in `sampleAgeUs` and `newestAgeUs`.
- **OTA pause**: Control-log export pauses automatically while a UART firmware update is running (`Update.isRunning() || coffee::ota::launchPending()`).
