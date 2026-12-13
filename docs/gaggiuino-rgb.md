# Sunton RGB scanout and Issue #18

The reported symptom is a brief horizontal shift around flash writes. This branch addresses three separate failure paths. An isolated display reproduced physical RGB data loss during writes. The measurements below separate that failure from delayed frame restarts and LVGL tearing.

## Hardware evidence, 2026-12-13

Sunton ESP32-S3 rev 0.2, 8 MiB embedded PSRAM, 16 MiB quad flash (ID 46:4018), no controller connected. The probe enables input on the existing PCLK and green bit 0 pads without disconnecting the LCD outputs. It counts rising PCLK edges gated by G0 using PCNT. The grid masks G0 except for a 64-pixel marker ending one pixel before the end of the last row. Each VSYNC reads and clears PCNT. The first partial interval is discarded. All runs had an idle count of exactly 64 before file activity.

| Mode | Runs | Incorrect marker samples / total | Worst VSYNC interval | Elapsed per run, ms |
| --- | ---: | ---: | ---: | --- |
| a, SDK | 2 | 58 / 483 | 43.638 ms | 869, 1650 |
| b, IRAM with SDK writes | 2 | 45 / 474 | 29.296 ms | 940, 937 |
| c, IRAM with short writes | 3 | 0 / 805 | 29.296 ms | 1540, 2049, 2045 |
| d, short writes plus concurrent redraw | 3 | 0 / 1346 | 29.299 ms | 6134, 6397, 8916 |

Runs were a-b-c, then d, then c-b-a-c-d-d. Mode d adds four 128 KiB write/flush/readback/delete rounds per boot and a core 1 full-screen copy with a moving bar, recording 21, 21 and 25 framebuffer swaps. All 19 scratch files passed readback. Counts include idle and settling. Of 2,151 valid marker samples in c and d, 907 were between the mounted and last read samples. The elapsed times include mounting and serial reporting. Allocation and erase timing vary. Expect slower large writes.

Moving restart into IRAM removed large gaps but left marker loss during writes even on a static screen. With the same driver, limiting individual SPI1 programs removed the observed loss. This supports bus starvation as the primary mechanism behind the displaced pixels. The SDK and branch are different implementations, so the a/b contrast is not a single-variable change. In b, missing TOTAL_EOF flags continued into settling after marker counts stabilized. Do not equate that counter with visible bad frames. All c/d runs reported zero incomplete chains, FIFO errors and recoveries.

The complete J1-enabled candidate booted with GT911 at 0x5d. During a 76-second serial capture the last report at 61.5 seconds had 2,063 frames, a maximum gap of 29.303 ms and zero incomplete chains, FIFO errors or recoveries. This image has no PCNT instrumentation. Neither test measures the light emitted by the panel. A correct marker does not exclude corruption elsewhere or an optical backlight fault. No camera recording or real shot was available.

SHA-256 of the tested images

- Initial a/b/c probe: `1b44e29987d113273c282ad94dcca73e2660fd9ded1342c4cf5fe2e71b44adcf`
- Probe including mode d: `a02745db2f8d42b6e6d6a1bbc8ff77bbd657fd6a169b1dda59b840d7bca0f951`
- Integrated display: `1d59cc95c2e737b0602c9b07c62fefa78461ad04a52fc8f09fbe828515f4b9af`

After the tests the original application was restored and the entire 0x640000-byte app1 partition matched its backup. The partition table and OTA selection records matched as well. A logical comparison of the two LittleFS snapshots found the same 17 files with identical SHA-256 contents and no scratch file. Only REBOOTS changed among the effective NVS keys. Raw filesystem sectors differ after allocation and deletion.

### History persistence check

Three separate launches of display-sim-8048 used the same isolated simulator state, with `--screen brew --brew` and a screenshot after 40, 40 and 54 seconds. For the third run only, the default profile phase duration was extended from 28 to 45 seconds. The main loop drives the firmware's ShotHistoryPlugin cooperatively on the host.

| Shot | Duration in header (ms) | Samples | File bytes | Maximum sample gap (ms) |
| --- | ---: | ---: | ---: | ---: |
| 0 | 28091 | 111 | 3842 | 258 |
| 1 | 28193 | 111 | 3842 | 256 |
| 2 | 45126 | 178 | 5852 | 257 |

All three v8 logs had strictly increasing timestamps, duration exit reason 5 and a matching completed index entry. The 416-byte index contained three 128-byte entries after its 32-byte header. The last shot exceeded the 4,096-byte sample buffer at sample 137, exercising a mid-shot flush. The SHA-256 hashes of shots 0 and 1 remained unchanged. This host test verifies record layout and persistence. It cannot measure cache outages, J1 latency or simultaneous physical brew operation.

## What the software establishes

1. **Frame restart can be delayed.** The bundled [IDF 4.4.7 RGB driver](https://github.com/espressif/esp-idf/blob/v4.4.7/components/esp_lcd/src/esp_lcd_rgb_panel.c#L289-L299) disables hardware auto-next-frame. Its [VSYNC handler](https://github.com/espressif/esp-idf/blob/v4.4.7/components/esp_lcd/src/esp_lcd_rgb_panel.c#L506-L543) restarts a one-shot transfer. In this board's precompiled qio_opi SDK, CONFIG_LCD_RGB_ISR_IRAM_SAFE is unset. The original linked restart routine was at 0x420ff2b0 in mapped flash. [Flash operations mask interrupts without the IRAM flag](https://docs.espressif.com/projects/esp-idf/en/v4.4.7/esp32s3/api-reference/system/intr_alloc.html). Missing the deadline explains a pause. A pause alone does not establish a sideways shift.
2. **The pixel stream can run short of data.** [Espressif describes](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/peripherals/lcd/rgb_lcd.html) direct external DMA bypassing the CPU cache, flash sharing the memory bus, and bandwidth starvation corrupting the picture. A cache outage alone does not prove a complete DMA outage. A CPU-refilled bounce buffer also needs access to its source during flash writes.
3. **Updating the active scan can tear.** The old LVGL buffers fed draw_bitmap, which copied into one live PSRAM framebuffer. A moving boundary between two UI states and a displaced static grid are different observations.

## Branch behavior

The Sunton-only driver uses the SDK's LCD and GDMA low-level interfaces, keeping the original GPIO routing, 14 MHz target and porches. Each frame has 768,000 bytes. At 820 × 500 clocks the nominal frame period is 29.29 ms. The two aligned PSRAM frames replace three full-screen allocations. Each has 191 internal DMA descriptors, with 4,032-byte chunks and a 1,920-byte tail. LVGL 8.4 direct mode synchronizes dirty regions between buffers. The last flush writes back the completed buffer and waits for VSYNC ownership transfer. A 120 ms timeout restarts the DMA under the same lock as the ISR. Any timeout counts as a failed timing test.

The SPI1 host table is copied to internal RAM during panel initialization. Only the default chip's write slicer changes. It delegates page and alignment rules to the [SDK slicer](https://github.com/espressif/esp-idf/blob/v4.4.7/components/spi_flash/memspi_host_driver.c#L208-L230) and caps each ordinary page program at 16 bytes. The [SDK write loop](https://github.com/espressif/esp-idf/blob/v4.4.7/components/spi_flash/spi_flash_chip_generic.c#L273-L300) retains write enable, completion checks, and error handling. The original table is restored on teardown.

At 80 MHz single-lane transfer, 64 bytes plus command and three address bytes occupy 6.8 µs on the wire. At 14 MHz RGB565 that corresponds to about 190 bytes of active pixels. A 16-byte payload takes 2 µs or 56 bytes. This is a wire-time estimate only. Arbitration, command gaps, FIFO occupancy, erase, reads, flash chip behavior and other bus masters need measurements. The cap can quadruple page-program operations per aligned block and increase latency for **every** ordinary main-flash writer, including history, settings, and OTA. Measure readback, storage throughput, control-link responsiveness and watchdog behavior before deployment. Revalidate on SDK or board changes.

## Reproduce the software checks

From the repository root with the PlatformIO environment active and a real embedded WebUI bundle, run

```sh
pio run -j 4 -e display-sim-8048 -e display-sunton8048 -e display-sunton8048-gaggiuino
bash test/sunton_rgb/run.sh
python test/sunton_rgb/check_elf.py
pio run -j 4 -c test/sunton_rgb/bench.ini
```

The host test links the simulator's real LVGL library and the Sunton branch of LV_Helper.cpp. It checks every pixel of 512 updates, unchanged front-buffer contents, exactly one presentation per update and none for idle refreshes. The ELF check inspects placement, literals and first-level calls. It does not execute the chip or prove transitive timing.

## Physical comparison

Use only a spare, disconnected Sunton display with a backed-up filesystem for the separate bench firmware. It replaces the running application, has no controller link, and never formats storage. It needs an existing mountable LittleFS partition with at least 512 KiB free. Each round writes, flushes, verifies and removes one 128 KiB scratch file. It refuses to overwrite an existing /rgb18-test.bin. A power interruption can leave that file behind.

Record the static grid and the 115200 baud UART log together. Use a short exposure at 120 fps or faster if available. Reset between selections. Send one lowercase character after the prompt.

| Mode | Scanout | Flash programs |
| --- | --- | --- |
| a | Bundled IDF driver | SDK default |
| b | Branch IRAM restart | SDK default |
| c | Branch IRAM restart | Capped at 16 bytes |
| d | Branch IRAM restart plus concurrent redraw | Capped at 16 bytes, four rounds |

Compare the idle grid, flash interval and three seconds afterward. Log readback status, elapsed time, maximum frame gap since the last sample, incomplete chains, FIFO/descriptor flags and recoveries. Samples separate idle, filesystem mount, write, read and settling. Frame and fault counts are cumulative. Mode a reports marker counts, frame count and gap. Check that the shortened counter stays zero in b and increases in c during the write. A zero value in c means the capped path has not been exercised. The integrated firmware uses cumulative maximum gap and reports every 1,024 frames on the next presentation, or upon timeout. In a/b/c the grid stays untouched after initial presentation. A shift during that interval excludes LVGL changes as a necessary trigger. A gap removed in b supports the restart hypothesis. A residual shift removed only in c supports bus contention. If a does not reproduce, keep the attribution open. A clean log cannot prove the optical result.

For the integrated build, check cold boot, idle and wake, theme and screen changes, high-rate chart updates, repeated short and long shot histories including close and index writes, profile/settings changes, near-full LittleFS, concurrent Wi-Fi/BLE and WebUI traffic and a separately authorized OTA test. Compare saved records and settings after restart. Fail on any visible flash, shift, tear, unexpected blanking, failed readback, missed frame, recovery, control-link loss or reset. Check diagnostic counters against the idle baseline and investigate every increase. Record the board, flash ID, build hash, run duration and video. Checks beyond the isolated bench and startup measurements above remain pending.


### Reviewing high-speed video

Use modes a/b/c with a fixed camera perpendicular to the grid. Lock focus, exposure and stabilization. Crop to the illuminated panel. Keep at least one camera pixel per panel pixel. With Python, NumPy and OpenCV, select a stable idle start and an end after the flash interval using playback timestamps. For example, for an 800 × 480 panel starting at camera pixel (80, 60), run

```sh
python test/sunton_rgb/inspect_grid.py --self-test
python test/sunton_rgb/inspect_grid.py capture.mp4 --roi 80 60 800 480 --start 1 --end 8
```

The script flags a change of at least six mean grayscale levels, or pixel changes exceeding 32 grayscale levels across 1% of the screen or 2% of any eight-row band. These are review thresholds, not hardware guarantees. Focus, rolling shutter, motion, compression, exposure or camera frame drops can mask or mimic a fault. Review flagged timestamps and the original video. A zero count alone cannot establish a pass.
