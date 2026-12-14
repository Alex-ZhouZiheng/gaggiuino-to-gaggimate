<h1 align="center">GaggiMate for Gaggiuino Gen3</h1>

<p align="center">
  <a href="README.md">English</a> · <b>简体中文</b>
</p>

<p align="center">
  <b>已经装好了 Gaggiuino？直接在上面跑 GaggiMate。</b><br />
  不加零件，不改线。备份，刷两块板，开始萃取。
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
    <img alt="咖啡机、Gaggiuino PCB v3.0 和 Sunton 屏幕保持原有接线和排线，只给两块板换固件" src="docs/assets/gaggiuino/how-it-connects-light.svg" width="860" />
  </picture>
</p>

这是 [GaggiMate](https://github.com/jniebuhr/gaggimate) 到 Gaggiuino Gen3 电子部分的非官方移植：控制器是带
STM32U585 核心板的 **Gaggiuino PCB v3.0**，屏幕是 **ESP32-8048S043C** 4.3 寸触摸屏。**你已经装好的东西全部原样保留**：
电路板、线束、传感器和咖啡机内部接线都不动。只需要给这两块板重刷固件就够了。

## 为什么简单

| | |
|---|---|
| 🔩 **零件全部保留** | 同一块控制板、同一块屏幕，热电偶、压力传感器和线束也都不变。不用买任何东西。 |
| 🔌 **0硬件改动** | 屏幕通过原有的那根排线和控制器通信。 |
| ↩️ **可还原** | 先备份 Gaggiuino 固件，之后随时可以刷回去。 |
| 📶 **USB 刷一次，之后走 Wi-Fi** | 首次刷机之后，控制器和屏幕的更新以及控制器日志都通过 Wi-Fi 进行。控制器留在机器里不用拆，控制器更新失败会自动回滚。 |

## 怎么刷

先拔掉咖啡机的电源插头，然后：

1. **控制器**：用 [STM32CubeProgrammer](https://www.st.com/en/development-tools/stm32cubeprog.html) 先备份
   Gaggiuino 固件，再刷入 [releases](../../releases) 里的 `gaggimate-gaggiuino-controller-dev.bin`。
2. **屏幕**：用 Chrome 或 Edge 打开[屏幕刷机页](https://alex-zhouziheng.github.io/gaggiuino-to-gaggimate/)，
   依次点 **Save screen backup**、**Check screen**、**Install GaggiMate**。芯片被锁定的屏幕（常见于 Gaggiuino
   认证供应商出售的屏幕）无法改装，检查这一步会告诉你。
3. **把所有东西按原样装回去**，开机，在电脑上运行[自检](docs/gaggiuino-after-flashing.md)。全部通过就完成了。

每个按钮都写清楚的分步说明：**[刷机指南](docs/gaggiuino-conversion.md)**（英文）。

## 屏幕界面

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/gaggiuino/screens-800x480.png" />
    <img alt="原生 800×480 横屏界面的三个画面：待机时钟；萃取界面，包括显示 Heating 的锅炉表盘、压力表盘、Adaptive v3 曲线、秤信息行、64 px 的温度和目标重量调节按钮以及 Flush/Brew 按钮；一杯正在萃取的咖啡，压力 6.9 bar，显示时间、重量、压力和流量读数，以及实时压力、流量、锅炉温度和杯中流量曲线" src="docs/assets/gaggiuino/screens-800x480-light.png" width="860" />
  </picture>
</p>

4.3 寸 800×480 屏幕上的待机、萃取界面和正在萃取的画面。界面专为这块宽屏原生设计：深色和浅色主题、锅炉与压力双表盘、
实时曲线和萃取图表、快速调温、配方管理，以及在屏幕上直接进行 Wi-Fi 更新。

## First Shot

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/gaggiuino/first-shot-dark.svg" />
    <img alt="本移植的第一杯意式浓缩：预浸阶段压力上升，滴落时回落，随后爬升到 8.6 bar 目标值，并在 26 秒的萃取中维持在 8.2 到 8.9 bar；44.7 秒时杯中达到 35.8 g" src="docs/assets/gaggiuino/first-shot-light.svg" width="860" />
  </picture>
</p>

一台改装后的 Gaggia Classic Pro 萃取的第一杯浓缩，由屏幕记录。它用的是 GaggiMate 自己的压力/流量曲线引擎、锁定市电过零点的
水泵相位控制，以及 Gaggiuino 原装的压力传感器。原始数据见 [first-shot.csv](docs/assets/gaggiuino/first-shot.csv)。

## 兼容性

| 部件 | 支持情况 |
|---|---|
| 控制器 | Gaggiuino PCB v3.0，搭配可插拔的 STM32U585 核心板（Black Pill） |
| 控制器（理论上） | Gaggiuino **PCB v4**（STM32U585 直接焊在板上）：芯片与 v3.0 相同，理论上可以使用，但未经测试。 |
| 屏幕 | 4.3 寸 800×480 Sunton **ESP32-8048S043C**，电容触摸（GT911），**前提是芯片没有被锁定**。Gaggiuino 认证供应商出售的屏幕可能开启了 flash 加密或安全启动，无法改装；屏幕刷机页会在写入任何内容之前先检查这一点。目前在一块未锁定的屏幕上测试过。不支持电阻屏版本（8048S043R）、其他尺寸和 ESP32-P4 屏幕。 |
| 线束、传感器 | 与 Gaggiuino Gen3 接线图一致，无需改动 |

### 已测试的机器

| 机器 | 市电 | 状态 | 报告 |
|---|---|---|---|
| Gaggia Classic Pro | 230 V / 50 Hz | 加热、水泵、压力曲线、开关、蒸汽和浓缩萃取均正常。 | [调试记录](docs/gaggiuino-bring-up.md#on-machine-results-2026-12-10) |
| **你的机器？** | | Gaggiuino Gen3 支持的其他机器都还没测试过 | [提交机器报告](../../issues/new?template=machine_report.yml) |

## 你能得到什么

在现有硬件上用上完整的 GaggiMate：

- 可设定压力、流量、温度和重量目标的萃取配方。
- 萃取历史、网页界面和蓝牙秤支持。
- 锅炉 PID 温控，热电偶故障和超温时自动关断。

GaggiMate 本身的用法见 [gaggimate.eu](https://gaggimate.eu/)。

目前已在市电下实测：

- 锅炉 PID 温控，以及 50 Hz 下的水泵相位控制。
- 压力曲线。
- 萃取和蒸汽开关、电磁阀和压力传感器。
- 屏幕与控制器之间的通信。
- 无线日志和无线更新。

> [!WARNING]
> **这是会切换市电的早期预发布版本。** 自 2026 年 12 月起只在一台机器（Gaggia Classic Pro，230 V / 50 Hz）上运行过。
> 请保留机器原有的温控器和热熔断器，调试期间不要让机器无人看管。使用前请先阅读[已验证的内容](docs/gaggiuino-after-flashing.md#status)。
> 风险自负。

## 参与贡献

这个移植目前只在一台机器上测试过，所以**其他机器的测试报告是最有价值的贡献**，其次是附带日志的 bug 报告和代码。
[CONTRIBUTING.md](CONTRIBUTING.md) 说明了如何提交机器报告或 bug、如何编译和测试，以及涉及市电切换的代码所需遵守的安全规则。

## 编译

```
pip install platformio
pio run -e controller-gaggiuino-dev        # 控制器，带诊断日志（调试阶段推荐）
pio run -e controller-gaggiuino            # 控制器，正式版，不输出日志
pio run -e display-sunton8048-gaggiuino    # 屏幕
```

屏幕的网页界面在编译时嵌入固件。请先运行 `scripts/build_webui.sh`（需要 Node.js），否则嵌入的只是一个空占位页。

| 环境 | 说明 |
|---|---|
| `controller-gaggiuino` | STM32U585 正式版：无 USB，日志关闭 |
| `controller-gaggiuino-dev` | STM32U585，带 USB-CDC 日志、过零/触发诊断和无线日志转发 |
| `display-sunton8048-gaggiuino` | Sunton 屏幕，控制器通信走屏幕上的 UART1 接口（GPIO17/18） |
| `display-sunton8048` | Sunton 屏幕，不连接控制器（用于界面开发） |
| `controller`、`display` 等 | GaggiMate 上游目标，未改动 |

## 文档

- [控制路线图](ROADMAP.md)：压力曲线修复、日志与回放、校准。
- [docs/gaggiuino-conversion.md](docs/gaggiuino-conversion.md)：两块板的刷机步骤（英文）。
- [docs/gaggiuino-after-flashing.md](docs/gaggiuino-after-flashing.md)：自检、更新、刷回 Gaggiuino、已测试内容（英文）。
- [docs/gaggiuino-bring-up.md](docs/gaggiuino-bring-up.md)：Gaggiuino 板级支持的工作原理（安全关断、看门狗、过零检测与水泵触发、
  压力输入、双分区更新），以及台架和上机测试结果（英文）。
- [CONTRIBUTING.md](CONTRIBUTING.md)：机器报告、bug 报告、编译和代码安全规则（英文）。
- [README.upstream.md](README.upstream.md)：GaggiMate 上游 README（英文）。

## 致谢与许可

GaggiMate 由 [jniebuhr](https://github.com/jniebuhr) 及其贡献者开发；本仓库保留了完整的上游提交历史。Gaggiuino 和
Sunton 的硬件支持是为本移植新写的。其中的硬件信息来自对电路板的实测和 Gaggiuino 公开的接线图，并与原固件对硬件的初始化方式
做过交叉核对。

本项目与 GaggiMate、Gaggiuino、Sunton 或 Gaggia 均无关联，也未获得其认可。关于本移植的问题请在本仓库的 issues 中提出。
Gaggiuino 是一个独立项目，本仓库不包含它的任何固件或源代码。产品名称仅用于说明兼容性；Gaggia 及其他名称均为其各自所有者的商标。

与 GaggiMate 相同，本作品采用 [CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/) 许可：
仅限非商业用途，需署名，衍生作品须以相同许可发布。
