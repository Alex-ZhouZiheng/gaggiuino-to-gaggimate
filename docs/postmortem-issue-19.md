# 复盘：连着蓝牙秤时从手机开始冲煮，屏幕重启（#19）

本文说明 #19 的出错位置、证据和修复。上游的 issue 和 PR 见文末。

行号对应：上游 `master` 的 `bcfa5c6`（2026-12-14）、NimBLE-Arduino 1.4.3、AsyncTCP 3.5.0、esp-arduino-ble-scales v1.0.7。

## 结论

- **现象**：蓝牙秤已连接时，从网页或手机 App 开始冲煮，屏幕（ESP32-S3）可能崩溃重启。此时泵还没启动。
- **原因**：秤的去皮命令在 `async_tcp` 任务上执行。NimBLE 1.4 用任务通知等待秤的回复，而 AsyncTCP 也用任务通知唤醒同一个任务。只要这时来一个 TCP 事件，等待就会提前结束，函数返回，栈上的 `taskData` 作废。秤的回复随后到达，NimBLE 的回调仍按旧地址去读，于是崩溃。
- **出错的代码**：问题出在 `BLEScalePlugin` 从别的任务直接调用秤驱动。这是上游代码，与 Gaggiuino 移植无关，`bcfa5c6` 里仍然存在。
- **修复**：`BLEScalePlugin` 里所有事件触发的秤操作和扫描启动，都改到插件自己的 `loop()` 任务上执行。对应本仓库提交 `6d1f44f4`。

## 出错过程

| 步骤 | 任务 | 位置 | 发生了什么 |
|---|---|---|---|
| 1 | `async_tcp` | `WebSocketHandler.cpp:240` | 收到 `req:process:activate`，直接调用 `controller->activate()` |
| 2 | `async_tcp` | `Controller.cpp:1242` | 触发 `controller:brew:prestart`。事件是同步分发的，监听函数就在当前任务上运行 |
| 3 | `async_tcp` | `BLEScalePlugin.cpp:95`、`:307` | `onProcessStart()` 调用 `scale->tare()` |
| 4 | `async_tcp` | 秤驱动，如 `eclair.cpp:65` | `writeValue(..., true)`，要求等待秤的回复 |
| 5 | `async_tcp` | `NimBLERemoteCharacteristic.cpp:787`、`:811` | 在栈上创建 `taskData`，把它的地址交给回调，然后用 `ulTaskNotifyTake()` 等待 |
| 6 | 其他任务 | `AsyncTCP.cpp:225`、`:233` | 来了新的 TCP 事件，对 `async_tcp` 调用 `xTaskNotifyGive()` |
| 7 | `async_tcp` | `NimBLERemoteCharacteristic.cpp:812` | 等待提前结束。`taskData.rc` 还是初始值 0，函数当作写入成功返回，`taskData` 作废 |
| 8 | `nimble_host` | `NimBLERemoteCharacteristic.cpp:851`、`:853` | 秤的回复到达，`onWriteCB` 从作废的栈里读出 `pATT`，按它取值时触发 LoadProhibited |

第 5 步和第 6 步用的是同一个任务的同一个通知值，FreeRTOS 分不清通知是谁发的。`writeValue()` 在等待前会清一次通知值（`:809`），这只能去掉之前残留的通知，挡不住等待期间新来的。

### 为什么是偶发的

- 必须有 TCP 事件正好落在"命令已发出、回复还没到"的这段时间里。手机连着网页时，WebSocket 一直有数据来往，很容易碰上。
- 必须使用要求回复的写法。看过的驱动中，Eclair 和 DiFluid 的去皮明确要求回复；Acaia、Bookoo、Eureka、Timemore、Varia、WeighMyBru 的去皮默认不要求。
- 从屏幕开始冲煮时，去皮在 UI 任务上执行。我们没有发现别的代码会通知这个任务，这条路径也没有出现过崩溃。

## 证据

2026-12-14 连续两次崩溃，都发生在 App 启动泵流量校准时，秤为 Eclair。两份崩溃转储的情况一致：

| | 转储 1 | 转储 2 |
|---|---|---|
| 崩溃任务 | `nimble_host` | `nimble_host` |
| 异常 | LoadProhibited（28） | LoadProhibited（28） |
| 回调参数 `arg`（寄存器 a5） | `0x3fcd9f80` | `0x3fcd9da0` |
| `async_tcp` 当时的栈指针 | `0x3fcd9fe0` | `0x3fcd9ea0` |
| `arg` 相对栈指针 | **低 96 字节** | **低 256 字节** |
| 从 `arg` 读出的 `pATT`（a8） | `0xfffffff6` | `0x8201526c` |
| 出错地址（EXCVADDR） | `0x00000016` | `0x8201528c` |

1. **`arg` 指向作废的栈。** Xtensa 的栈向低地址增长，比栈指针低的内存不再属于任何有效的函数。两次的 `arg` 都落在 `async_tcp` 的这个区域里。
2. **出错地址对得上。** `onWriteCB` 先执行 `l32i a8, a5, 0` 读出 `pATT`，再执行 `l32i a10, a8, 32`。两次的出错地址都正好是 `a8 + 0x20`。
3. **崩溃位置就是 `onWriteCB`。** 调用栈为 `nimble_port_run` → ACL 接收 → `ble_att_rx` → `ble_gattc_rx_write_rsp` → `onWriteCB`。

第 3 点的限制：手上没有与转储完全对应的 ELF。重新构建的同一提交地址整体偏移约 0xE8，修正后各帧都能对上。第 1、2 点只用到转储里的寄存器和指令，不依赖这个修正。

## 修复

只改 `src/display/plugins/BLEScalePlugin.{cpp,h}`，以及模拟器的替身 `sim/web/blescale_stub.cpp`。

| 操作 | 原来 | 现在 |
|---|---|---|
| 去皮（冲煮、研磨开始，手动去皮） | 在调用者的任务上执行 | 提交请求，由 `loop()` 执行；调用者最多等 750 ms |
| 停止秤计时 | 在触发 `controller:brew:end` 的任务上执行 | 设置标志，由 `loop()` 执行 |
| 启动扫描 | 在调用者的任务上执行 | 设置标志，由 `loop()` 执行 |

- **为什么放在 `loop()`**：它运行在 Arduino 的 `loopTask` 上。我们查过本项目、Arduino 框架和依赖库，除了 NimBLE 自己，没有别的代码通知这个任务。
- **为什么要等待**：冲煮必须从已去皮的重量开始。`loop()` 可能正卡在连接秤的过程中，所以等待设了上限。
- **超时的请求会丢弃**：否则迟到的去皮会在萃取中途把秤清零。超时后冲煮照常开始，但这一杯没有去皮。

### 考虑过的其他方案

- **升级到 NimBLE-Arduino 2.x**：`master` 分支的 `NimBLEUtils::taskWait()` 已改用信号量，从根本上避免了这个冲突。但 2.x 的 API 不兼容，秤驱动库也要一起改，不适合作为一个小修复。
- **去皮改成不要求回复**：只能绕过部分驱动，而且会丢掉写入失败的信息。
- **只把网页触发的 `activate()` 移出 `async_tcp`**：能解决这条路径，但其他任务仍然可以直接调用秤驱动。

## 验证情况

- 屏幕的三个构建环境都通过：两个 Sunton 固件和 SDL 模拟器。
- 实机：Eclair 秤已连接，完整冲煮一杯（35.5 秒，35.9 g），没有重启，没有新的崩溃转储，也没有去皮超时的警告。修复前，同样连着秤的两次都崩溃了。
- **还不充分**：有效的实机验证只有这一杯。日志不记录冲煮从哪里开始，"从手机开始"是根据 WebSocket 在冲煮开始前 3 秒连上来判断的。
- 没有单元测试：插件直接依赖 NimBLE，无法在 `env:native` 里运行。

## 上游进展

- Issue：[jniebuhr/gaggimate#1112](https://github.com/jniebuhr/gaggimate/issues/1112)
- PR：[jniebuhr/gaggimate#1113](https://github.com/jniebuhr/gaggimate/pull/1113)，基于 `bcfa5c6`，分支为 fork 上的 `fix/scale-writes-on-loop-task`。

提交前查过上游的 issue 和 PR，没有相同的问题：

- #1085 也崩在 `nimble_host`，但它是 `abort()`，从触摸屏触发，而且 MY_SCALE 的去皮不要求回复。
- #670 和 #591 处理的是"秤还没归零就开泵"，不是崩溃。#670 改的是同一个函数，会和本 PR 冲突。
- NimBLE 2.x 曾在 #408 合入，随后被 #455 回退。

待办：

1. 连着秤从手机再开始冲煮几次，最好 5 次以上，把结果补充到 PR。
2. 签署上游的 CLA：在 Discord 上联系 @jniebuhr。
