<div align="center">
  <img src="res/about-logo.png" height="160" alt="Battery Monitor logo" />
  <h1>Battery Monitor</h1>
  <p><b>轻量化游戏外设电量 / 状态托盘监控</b></p>
  <p><sub>多品牌电量监控 · 雷柏外设控制 · VGN 蜻蜓 F2 TURBO+ 鼠标设置 · 竹林鸟烛龙 ZG4 耳机设置</sub></p>

  <p>
    <a href="https://github.com/KyRnln/rapoo-tray/releases"><img src="https://img.shields.io/badge/GitHub-Releases-blue?style=flat-square" alt="GitHub Releases" /></a>
    <img src="https://img.shields.io/badge/Platform-Windows%2010%20%7C%2011-0078D6?style=flat-square&logo=windows" alt="Platform" />
    <img src="https://img.shields.io/badge/Framework-WinUI%203%20%2F%20Windows%20App%20SDK-0078D4?style=flat-square&logo=windows" alt="Framework" />
    <img src="https://img.shields.io/badge/Language-.NET%208%20%2B%20C%2B%2B17-512BD4?style=flat-square&logo=dotnet" alt="Language" />
    <img src="https://img.shields.io/badge/License-MIT-green?style=flat-square" alt="License" />
  </p>
</div>

---

## 💡 项目简介

Battery Monitor 是一款面向 Windows 10 / 11 的外设电量监控工具。它通过 C++ HID 核心读取设备状态，用 WinUI 3 展示鼠标、键盘、耳机等设备的电量和连接信息。

本文介绍 `main` 分支的功能。下载版的功能和系统要求见 [GitHub Releases](https://github.com/KyRnln/rapoo-tray/releases)。

## 任务栏与浮窗

任务栏默认只显示设备图标和电量百分比。设备名称、进度条和详细参数放在浮窗里，不占用常驻空间。

| 操作 | 结果 |
| :--- | :--- |
| 悬停在某个设备上 | 查看设备名称和电量，便于区分同类设备 |
| 左键单击任务栏电量区 | 打开或收起设备列表，查看连接方式及设备支持的详细参数 |
| 单击浮窗内带箭头的 F2 TURBO+ 或 ZG4 设备卡片 | 打开该设备的独立设置窗口，再次单击可回到同一窗口 |
| 右键单击任务栏电量区或托盘图标 | 打开设置，可调整外观、重命名设备、置顶设备或设置开机启动 |
| 单击浮窗中的刷新按钮 | 请求重新读取设备状态 |

### 个性化设置

- **显示内容**：图标 + 百分比（默认）、仅百分比或仅图标。宽度随内容自动调整。
- **多设备**：按设备管理中的顺序从左到右排列，显示上限可设为 1～5 个。旧版的纵向排列设置不再生效。
- **间距**：图标、数字与充电闪电之间使用相同的间距，可调范围为 0～8，默认 4。
- **外观**：可调整停靠位置、整体上下偏移、图标大小及偏移、数字大小和配色。图标与数字可分别选择跟随主题、纯黑或系统强调色。
- **电量提示**：未充电时，11%～20% 为橙色，10% 及以下为红色。充电时，任务栏与浮窗均使用绿色闪电标识。

首次使用时，设备图标默认为 16 px，数字字号为 15 pt，整体向上偏移 2 px。已有的大小和偏移设置会保留。

### 文字与深色模式

任务栏使用 DirectWrite 在 CPU 上生成图标和数字的灰度位图，按当前 DPI 对齐物理像素，以 1:1 比例绘制到透明窗口。相同字形可复用缓存，无需额外创建 Direct3D 设备。

选择“跟随系统主题”时，深色模式使用纯白前景色。为改善细笔画的可读性，程序只调整抗锯齿边缘的透明度，不扩张字形，也不改变元素间距。浅色模式沿用原始字形。

深浅主题使用独立缓存。深色模式的覆盖率补偿公式为 `α′ = α^0.8`（α 取值 0～1），仅在生成字形缓存时计算。图标大小、字号或 DPI 改变导致像素尺寸变化时，程序会重建缓存。

### VGN 设备

**Dragonfly F2 系列** 同时连接 USB 线和 2.4G 接收器时，浮窗只显示一张设备卡片。两个接口共用近期电量记录。程序优先采用实时读数，两个接口读数同等有效时优先使用 USB。

浮窗通过只读查询显示设备支持的参数，包括 DPI、档位、回报率、LOD、休眠时间、运动同步、传感器角度和消抖。F2 TURBO+ 休眠或关机后，如果接收器仍连接，任务栏会以灰色显示最近一次电量，浮窗会标注“上次”。

## 🖱️ VGN 蜻蜓 F2 TURBO+ 独立设置

通过 **USB 数据线** 或 **2.4G 接收器** 连接鼠标。单击任务栏电量区，再单击浮窗中带箭头的 **Dragonfly F2 Turbo+** 卡片。窗口顶部显示对应配色的鼠标图、连接方式、电量和当前板载配置。

| 浅色主题 · 性能 | 深色主题 · 按键 |
| :---: | :---: |
| ![F2 TURBO+ 性能页，显示 DPI、回报率和传感器设置](.screenshots/f2-settings-light.png) | ![F2 TURBO+ 按键页，选中后退键](.screenshots/f2-settings-dark.png) |

截图使用模拟设备数据。四款鼠标产品图来自 VGN V HUB，随程序提供。

| 页面 | 操作 |
| :--- | :--- |
| **性能** | 设置 1～6 档 DPI、X/Y 轴灵敏度和档位颜色。可调回报率（125～8000 Hz）、抬升高度（0.7～1.7 mm）、休眠时间（10 秒～15 分钟）、按键和滚轮消抖、传感器模式、Motion Sync、直线修正、波纹控制、20K 传感器帧率与角度微调。单击 **应用性能设置** 保存。 |
| **按键** | 为六个按键分配鼠标操作、滚动、DPI 切换、键盘组合键、多媒体、连点、宏或配置循环，也可禁用按键。每个宏最多 70 个动作。改左键前请先给另一个按键分配左键功能。单击 **应用按键设置** 保存。 |
| **设备** | 切换四套板载配置，查看固件版本和 F2 使用手册，恢复默认设置。通过接收器连接时还可选择无线射频策略、查看接收器固件和配对鼠标。固件升级请使用 VGN V HUB。 |

切换页面会保留编辑内容。**刷新** 和 **切换配置** 会重新读取鼠标，覆盖尚未应用的更改。鼠标在同一接收器上休眠时，窗口会保留草稿，唤醒后即可继续应用。

重新配对时，请仅保留目标接收器，拔下鼠标数据线并将开关拨至 2.4G。在 **设备** 页单击 **配对接收器**，确认开始后，在 20 秒内同时长按鼠标左键、中键和右键，直到指示灯闪烁。鼠标离线时也可从接收器卡片进入此页面。

## 🎧 竹林鸟烛龙 ZG4 独立设置

插入 ZG4 的 **2.4G 接收器** 并打开耳机。单击任务栏电量区，再单击浮窗中带箭头的 **ZG4 设备卡片**。窗口顶部显示耳机图、连接状态和电量。

| 浅色主题 | 深色主题 |
| :---: | :---: |
| ![浅色设置页，左上角显示黑色 ZG4 耳机](.screenshots/zg4-settings-light.png) | ![深色设置页，左上角显示银白色 ZG4 耳机](.screenshots/zg4-settings-dark.png) |

上图使用模拟设备数据。耳机产品图来自竹林鸟 Z HUB，随程序提供。

| 页面 | 操作 |
| :--- | :--- |
| **音频** | 调整耳机、麦克风和提示音的音量与静音状态，设置虚拟 7.1 环绕声、通话音效和麦克风侦听。单击 **应用音频设置** 提交更改。 |
| **均衡器** | 读取耳机当前曲线，或从 23 套内置预设中选择一套。可调整十个频段的频率、Q 值、增益和滤波器类型，以及总增益。单击 **应用到耳机** 后，程序会写入并读回曲线进行核对。 |
| **底座** | 连接耳机和底座后单击 **刷新**，在均衡器页选好曲线，再从底座页的六个位置中选择一个，单击 **写入所选位置**。灯效、亮度、速度和颜色通过 **应用灯光** 单独保存。 |
| **设备** | 查看耳机和接收器的固件版本、MAC 地址及型号标识。定时关机可选 5、10、15、30 或 60 分钟，也可关闭。恢复默认设置、恢复出厂设置和解除配对均需再次确认。 |

切换页面会保留正在编辑的内容。单击窗口右上角的 **刷新** 会重新读取设备并放弃尚未应用的更改。刷新前可先保存自定义曲线，本地预设文件位于 `%LOCALAPPDATA%\BatteryMonitor\zg4-eq.json`。若某套预设已占用另一个底座位置，请先另存为新预设，再写入目标位置。

耳机离线时，接收器仍可提供设备信息，已连接的底座仍可调整灯光。程序检测到本机的 Z HUB 或随附的 ZG4 手册后，会在 **设备** 页显示对应入口。固件升级由 Z HUB 完成，升级后单击 **刷新** 读取新版本。

---

## 📋 支持设备列表 (Supported Devices)

### 🖱️ 雷柏 Rapoo（二代 Nordic 架构 · 完整功能）

| 设备系列 | 连接模式 | VID | PID | 支持状态 |
| :--- | :--- | :--- | :--- | :---: |
| **VT0 / VT1 / VT2 / VT2S 系列** | 2.4G 无线 / USB 有线 | `0x24AE` | `0x14xx` / `0x46xx` | ✅ 完整功能 |
| **VT3 / VT3S / VT4 系列** | 2.4G 无线 / USB 有线 | `0x24AE` | `0x14xx` / `0x46xx` | ✅ 完整功能 |
| **VT6 / VT7 / VT7S / VT8 / VT9 / VT9S 系列** | 2.4G 无线 / USB 有线 | `0x24AE` | `0x14xx` / `0x46xx` | ✅ 完整功能 |
| **P5 PLUS / P6 PLUS 充电底座** | USB / 无线 | `0x24AE` | `0x4827` / `0x4825` | 🔑 待验证 |
| **V700DIY-98 / 87 / 75 键盘** | 2.4G 无线 / USB 有线 | `0x24AE` | `0x19xx` / `0x48xx` | 🔑 待验证 |

> 完整型号映射见 [src/device_manager.cpp](src/device_manager.cpp) 中的 `VERIFIED_MODELS` 映射表。

### 🎧 多品牌外设（标准化电量聚合）

| 品牌 | 识别方式 | 支持功能 | 支持状态 |
| :--- | :--- | :--- | :---: |
| **罗技 Logitech** | HID++ 2.0 统一电量 (`VID_046D`) | 电量、充电状态 | ✅ 支持 |
| **西伯利亚 Xiberia** | 私有耳机协议 (`VID_36F9`) | 电量、在线状态 | ✅ 支持 |
| **竹林鸟 ZhuAudio 烛龙 ZG4** | 2.4G 接收器 (`3654:5055`，产品名 `ZhuAudio ZG4`) | 电量、连接状态、音频、均衡器、底座、定时关机和设备管理 | 已实测在线状态与电量。充电、底座灯光和设置写入待实机验证 |
| **雷蛇 Razer** | 专有 91 字节 Feature Report 协议 (`VID_1532`) | 电量、充电状态、2.4G HyperSpeed 连接识别、休眠保活 | ✅ 支持 |
| **黑峡谷 Hyeku** | 2.4G 无线接收器识别 (`VID_32C2`) | 键盘设备聚合、2.4G 无线状态监控、自定义命名与置顶 | ✅ 支持 |
| **VGN 蜻蜓 F2 TURBO+** | USB 有线 (`391D:1036`) / 2.4G 接收器 (`391D:1A31`)，MID 71～74 | 电量、性能、按键与宏、板载配置、无线射频和配对 | 2.4G 状态与参数读取已实测。USB 连接、设置写入、配对与恢复默认通过模拟设备测试 |
| **其他 VGN 游戏外设** | `y2` 私有协议 (`VID_391D` / `VID_3837` / `VID_258A`，UsagePage `0xFF02`，Report ID `0x08`) | 电量、连接模式（USB 有线 / 2.4G 无线）、充电状态、**只读** DPI / 档位 / 回报率 / LOD / 休眠 / 消抖 / 运动同步 | ✅ 支持 |
| **ATK / VXE** | 标准 HID 电池 (`VID_373B`) | 电量 | ✅ 支持 |
| **微软 Microsoft** | 标准 HID 电池 (`VID_045E`) | 电量 | ✅ 支持 |
| **索尼 Sony (DualSense)** | 标准 HID 电池 (`VID_054C`) | 电量 | ✅ 支持 |
| **苹果 Apple (AirPods / Magic)** | 标准 HID 电池 (`VID_05AC`) | 电量 | ✅ 支持 |
| **Keychron** | 标准 HID 电池 (`VID_3434`) | 电量 | ✅ 支持 |
| **Pulsar / Lamzu** | 名称识别 | 电量 | ✅ 支持 |
| **通用蓝牙 BLE / 标准 HID 电池外设** | 蓝牙 GATT / HID Battery System | 电量 | 🔑 视设备而定 |

### 💡 通用兼容机制与型号提报指南

1. **二代 Nordic 架构全功能即插即用**：
   雷柏二代游戏外设（基于 Nordic 54L15 / 3950 方案）在底层报文协议（UsagePage `0xFF00`、Report ID `0x07` 与控制指令集）上完全统一。即使您的设备尚未打标，程序也会自动以 **`通用`** 模式挂载运行，**电量读取、DPI 切换、回报率设置与休眠控制均支持使用**。
2. **一键提取设备硬件 PID 并提交 PR（仅需 1 行代码）**：
   插入设备后，执行项目根目录下的 `tools/get_mouse_pid.ps1`，脚本会自动提取硬件 PID 并生成代码片段复制到剪贴板；也可在 PowerShell 中手动执行：
   ```powershell
   Get-PnpDevice -PresentOnly | Where-Object { $_.InstanceId -like "*24AE*" } | Select-Object FriendlyName, InstanceId
   ```
   在 `src/device_manager.cpp` 的 `VERIFIED_MODELS` 映射表中添加对应行（如 `{ L"14xx", L"雷柏 VT9 Pro" }`），提交 PR 即可合并！

---

## 🔌 TrafficMonitor 插件使用指南

本项目提供官方适配的 TrafficMonitor 扩展插件（`rapoo-plugin.dll`），可在系统监控软件 [TrafficMonitor](https://github.com/zhongyang219/TrafficMonitor) 的任务栏窗口与主悬浮窗中显示鼠标状态。

### 显示项目
- **鼠标电量**（例如：`M: 85%`，充电时显示为 `M: ⚡85%`）
- **鼠标 DPI**（例如：`DPI: 800`）
- **悬停信息 (Tooltip)**：鼠标悬停在监控项上可查看型号、连接模式（2.4G/USB）、详细电量与当前档位。

### 安装步骤
1. 前往 [Releases](https://github.com/KyRnln/rapoo-tray/releases) 下载 `rapoo-plugin.dll`。
2. 将 `rapoo-plugin.dll` 放置于 TrafficMonitor 根目录下的 `plugins` 文件夹中。
3. 重启 TrafficMonitor（或在右键菜单中选择“更多功能” -> “插件管理” -> “重新加载插件”）。
4. 在“选项” -> “任务栏窗口设置”或“主窗口设置”中，勾选“鼠标电量”和“鼠标DPI”即可。

---

## 📥 下载与安装

请前往 [GitHub Releases](https://github.com/KyRnln/rapoo-tray/releases) 查看各版本的下载文件和系统要求。

- **WinUI 3 便携版**：完整解压后运行 `BatteryMonitor.exe`，保留同目录的 `rapoo_core.dll`、运行时及资源文件。不要单独复制 EXE。
- **TrafficMonitor 插件 (`rapoo-plugin.dll`)**：供 TrafficMonitor 用户按需下载使用。

> 程序启动后常驻任务栏和系统托盘，不会自动弹出主窗口。切换版本前，请先退出正在运行的实例。
>
> 运行日志位于 `%LOCALAPPDATA%\BatteryMonitor\logs\`（`app.log` 与 `managed.log`），可用环境变量 `BATTERYMONITOR_LOG_DIR` 覆盖目录。

---

## 🔬 技术协议解析 (Protocol Reverse Engineering)

程序通过 Windows 原生 HID API 与设备专有端点建立通信：

### 1. 被动状态接收端点 (UsagePage: `0xFF00`, Usage: `0x0002`)
通过中断传输接收 Report ID 为 `0x07` 的实时状态包（支持 `0xB0` 前缀与直接载荷两种帧格式）：
- `Byte [1]`：设备标识 / 帧前缀（`0xB0` 为扩展帧，`0xB1`~`0xB3` 为非状态帧）
- 载荷 `[1]`：当前 DPI 档位索引（从 0 开始）
- 载荷 `[2..3]`：X 轴 DPI 数值（16 位小端序整数）
- 载荷 `[6]`：活跃 / 充电状态标志
- 载荷 `[7]`：物理电量百分比（`0x00` ~ `0x64`，即 0% ~ 100%）

### 2. 双向控制与心跳检测通道 (UsagePage: `0xFF00`, Usage: `0x000E` / `0x000F`)
通过 33 字节 Command Report (`0x06`) 与 Feature Report (`0x08`) 实现寄存器读写、回报率读取与离线状态判定：
- **写入寄存器**：向 Usage `0x000E` 写入 `[0x06, 0xA5, 0xA5, 0x01, Addr, Bank, Value, ...]`。
- **读取寄存器与心跳**：向 Usage `0x000E` 发送读取命令后，通过 Usage `0x000F` 调用 `HidD_GetFeature` 获取 33 字节应答。若设备休眠或关机，通道立即产生超时应答，程序由此判定设备进入离线状态。

### 3. 多品牌电量查询
- **罗技 HID++ 2.0**：通过长报文 (`0x11`) 查询 IRoot 特性索引，再调用统一电量特性 `0x1004` / `0x1000`。
- **标准 HID 电池**：读取 `HID_USAGE_PAGE_GENERIC_DESKTOP` 下的 `Battery Strength` 上报值。
- **Xiberia 耳机**：向 UsagePage `0xFF90`（Report ID `0x55`）发送状态查询帧并解析电量与在线标志。
- **竹林鸟 烛龙 ZG4**：仅在产品名和 HID 接口匹配时查询 `MI_04 / Col03`（`FF05:0001`，64 字节，输出 `CD`、输入 `CE`）。先校验 `02` 在线状态及 CRC，再用 `FE 07` 读取电量，跳过 `FC` 确认帧并核对回复序号。电量字节低 7 位为百分比，最高位为充电标志。已在线但电量读取失败时沿用该接收器的上次读数，无缓存显示 `--`。其他竹林鸟型号仅在 Windows 提供电量时按名称识别，不发送 ZG4 指令。协议参考：[ZG4 只读电量笔记](https://github.com/wushuai0802/myfinder-device-battery/blob/HEAD/docs/zhuaudio-zg4.md)。
- **雷蛇 Razer**：向 91 字节专有 Feature Report 端点发送查询指令，`cmdClass = 0x07, cmdId = 0x80` 获取 0~255 电量数值，`0x07, 0x84` 读取充电状态，校验采用 Byte 3~88 的异或 CRC。对 2.4G HyperSpeed 接收器休眠超时状态（`0x04`）实现无感缓存保活与平滑重连。
- **VGN 游戏外设（y2 协议）**：电量不在任何 Feature Report 里（`UsagePage 0xFF04` 只返回常量 `06 00 00 64 64 64 DC 88`），真实数据位于 `UsagePage 0xFF02 / Usage 0x0002` 的 17 字节输入/输出报告（Report ID `0x08`）：
  - 请求帧：`[0]=0x08 [1]=cmd [2]=0 [3]=addrHi [4]=addrLo [5]=len [6..15]=payload [16]=(0x55 - sum([0..15])) & 0xFF`
  - 应答帧：`[1]=cmd 回显 [5]=子类型 [6]=原始电量 [7]=充电标志 [8..9]=电压 mV（大端）[16]=校验`
  - **必须按官方顺序唤醒**：`0x03 DeviceOnLine` → `0x02 PCDriverStatus` → `0x08 ReadFlashData(addr=0,len=10)` → `0x04 BatteryLevel`；休眠中的鼠标对单独的电量查询完全不应答。
  - 程序根据电压和充电状态换算电量，切换有线与无线连接时沿用近期读数。重新启动后可恢复 30 分钟内的电量记录。拔线后，若设备上报值与电压换算值接近且都明显高于显示值，程序会校准电量。详见 [VGN 电量计算](src/vgn_battery.h)。
  - 浮窗监控通过 `0x08 ReadFlashData` 只读查询 EEPROM（`addr 0 / 10 / 160 / 170 / 189` 与 3955 传感器 DPI 区 `6912`）。传感器角度开关取自 `AngleTuneState`（addr 191），微调值取自 `AngleTune`（addr 189），两者按官方 `0x55` 校验位判定有效性。F2 TURBO+ 的休眠值（addr 173）以 10 秒为单位。
  - 电量查询与外部设备扫描均为 60 秒一次；只读 EEPROM 参数每 10 分钟刷新一次，读取失败时约 30 秒重试；插拔设备或点击刷新按钮会立即触发。全屏游戏期间暂停 HID 扫描。
  - 有线/无线按 PID 区分：`VID_391D PID_1036` 为 USB 线连接，`VID_391D PID_1A31` 为 2.4G 接收器。合并两个接口后优先显示 USB 连接，充电状态以选用的电量读数为准。

### 4. ZG4 设备设置

设置窗口通过设备 ID 匹配接收器，读取设置时核对型号 `MID 0x1005`。耳机播放音量、麦克风音量和麦克风侦听通过对应的 Windows 音频端点调整。均衡器、提示音、定时关机和底座灯光通过 HID 通道读写。

电量轮询与设置请求依次访问接收器。查询超时或回复不完整时，程序会重试一次。设置指令只发送一次，音频、均衡器、定时和灯光等设置会读取设备返回值进行核对。实现见 [ZG4 通信协议](src/zhuaudio_zg4.h)、[设备设置](Services/Zg4Device.cs) 和 [Windows 音频控制](Services/Zg4Audio.cs)。

### 5. F2 TURBO+ 设备设置

程序根据 VID/PID、产品名和 HID 接口 `MI_01&Col05`（`FF02:0002`，17 字节）识别设备。设置窗口还会核对 CID 118、MID 71～74 和连接类型。电量轮询与设置请求共用同一把通信锁。

应用性能和按键设置时，程序核对板载配置与原始值，按每片最多 10 字节写入有变化的内容，并逐片读回确认。写入失败时，程序尝试按相反顺序恢复已写入的内容。如果无法确认恢复结果，窗口会提示重新读取并检查设置。实现见 [HID 命令检查](src/vgn_f2.h)、[设备通信](Services/F2Device.cs)、[性能参数](Models/F2Performance.cs) 和 [按键与宏](Models/F2Bindings.cs)。

---

## 🛠️ 源码编译 (Build from Source)

编译环境为 Windows 10 / 11 (x64)、.NET 8 SDK 和 MinGW-w64 (GCC 9+)。DirectWrite 渲染需要工具链提供 `dwrite_2.h` 和 `wrl/client.h`。

### 1. 编译并运行便携版 (Release)

在项目根目录打开 PowerShell 或命令提示符，运行以下命令。

```powershell
.\build.bat
```

脚本先关闭当前 Windows 会话中从本项目 `bin` 目录启动的实例，编译 C++ 核心并发布 WinUI 3 应用。签名和完整性设置完成后，脚本会自动启动 `bin\Release\BatteryMonitor.exe`。

便携版包含 .NET 运行时、Windows App SDK 和设备资源。复制到其他电脑时，请保留整个 `bin\Release` 目录。编译中间文件位于 `obj` 目录。

#### 代码签名与完整性级别

构建脚本会为 `BatteryMonitor.exe` 和 `rapoo_core.dll` 添加并验证 Authenticode 签名，然后将两个文件的强制完整性标签设为 `Medium`。若项目目录带有 `Low` 标签，这一步可以避免程序继承低完整性级别，导致任务栏条和托盘图标无法显示。

默认没有配置证书时，构建脚本会创建一张仅用于本机的自签名开发证书，并将它加入当前 Windows 用户的受信任根和受信任发布者存储。这样本机可以验证文件签名，但**其他电脑仍不会信任这张证书，SmartScreen 仍可能提示未知发布者**。

发布给其他用户时，请使用受信任 CA 颁发的代码签名证书，并在构建前设置：

```powershell
$env:BATTERYMONITOR_SIGN_PFX = "C:\secure\codesign.pfx"
$env:BATTERYMONITOR_SIGN_PFX_PASSWORD = "PFX密码"
# 可选：自定义时间戳服务器；设为 none 则不签名时间戳
$env:BATTERYMONITOR_SIGN_TIMESTAMP = "http://timestamp.digicert.com"
.\build.bat
```

也可以使用已安装到证书存储的证书指纹：

```powershell
$env:BATTERYMONITOR_SIGN_THUMBPRINT = "证书指纹"
.\build.bat
```

`.pfx` 文件及其密码不要提交到仓库。签名后的文件可用 `Get-AuthenticodeSignature` 检查状态是否为 `Valid`。普通代码签名证书仍可能需要积累信誉；EV 代码签名证书通常能更快通过 SmartScreen。

### 2. 编译 TrafficMonitor 插件 (可选)

```cmd
cd plugin
build_plugin.bat
```

输出产物：`bin\rapoo-plugin.dll`

---

## 🤝 鸣谢与致敬 (Credits & Acknowledgments)

- **[@Nuitfanee](https://github.com/Nuitfanee)** ([ClickSync](https://github.com/Nuitfanee/ClickSync))：提供了雷柏双向控制协议逆向与寄存器地址映射的关键技术启发。
- **[@dts-dan](https://github.com/dts-dan)** ([logi-tray](https://github.com/dts-dan/logi-tray))：提供了托盘电池图标的设计灵感与创意启发。
- **[@hsb689](https://github.com/hsb689)**：提供了雷柏 VT3S 系列硬件 PID 数据。
- **[@sAchNMN](https://github.com/sAchNMN)**：提供了雷柏 VT3 MAX 系列硬件 PID 数据。
- **[@lbyisme](https://github.com/lbyisme)**：提供了雷柏 VT3 V2 系列硬件 PID 数据。

---

## ⚠️ 免责声明 (Disclaimer)

1. 本项目为个人开源业余作品，旨在为无线外设用户提供轻量、低占用的系统级托盘助手，**非雷柏官方出品**。
2. “雷柏”与“RAPOO”商标及产品名称所有权归深圳市雷柏科技股份有限公司所有。
3. 软件按“原样”（AS IS）提供，作者不对使用过程中可能出现的任何偶发问题承担法律责任。

---

## 📄 开源许可证 (License)

本项目基于 [MIT License](LICENSE) 开源。
