# SoftAP 网页配网（替代 SmartConfig）

## 目标

在已可用的 WiFi NTP 桌面时钟固件（`src/main.cpp`，SmartConfig 配网）基础上，把配网方式改成 **SoftAP + 内置网页配网**，解决鸿蒙手机装不了 EspTouch 的问题：

1. **无凭据 / 连不上 / 用户主动重配**时：开启 SoftAP 热点，72x40 屏幕显示热点提示与 `192.168.4.1`，运行 80 端口 WebServer。
2. 手机连上热点后，浏览器打开 `http://192.168.4.1`，页面提供 **SSID 扫描列表 + 手动输入框 + 密码框 + 提交**。
3. 提交后保存到 Preferences(NVS)，返回成功页，随后重启；重启后走 STA 连接 + NTP 时钟。
4. **有凭据时**：正常 STA 连接 + NTP，不启动 AP。
5. 保留 BOOT(GPIO9) 短按翻页、长按清凭据重进配网、72x40 显示、非阻塞 loop、`[BOOT]/[WIFI]/[TIME]/[BTN]/[STATUS]` 日志标签与 NTP 时钟。

## 非目标

- 不做 Captive Portal 强制跳转（不引入 `DNSServer`，用户手动访问 `192.168.4.1`，页面与屏幕写清楚）。
- 不引入新库（`WebServer.h` 随 Arduino-ESP32 core 自带；不新增 `lib_deps`）。
- 不改 `platformio.ini`、不改板型/flash/USB 配置、不升级依赖。
- 不做 HTTPS、不做配网页登录鉴权、不做多语言、不做 OTA。
- 不改 `tools/capture_serial.py`、`opencode-free-call.sh`、`oc_bridge.py` 等无关文件。
- 不把 LED 作为验收项（GPIO 未实测确认）。
- 不硬编码任何目标 WiFi 的 SSID/密码（只允许硬编码 AP 自身的短时密码）。

## 现状与约束

**已实测硬件/环境（直接复用）：**
- 目录 `/home/pico/文档/默认项目`，git 仓库（main，**无 commit，全部 untracked**）。**不要用 `git diff` 作基线**，改动前先备份。
- PlatformIO Core 6.1.19（`~/.local/bin/pio`，命令前 `export PATH="$HOME/.local/bin:$PATH"`）；`espressif32@6.9.0`、Arduino framework、`board = esp32-c3-devkitm-1`、`board_build.flash_mode = dio`、`build_flags = -DARDUINO_USB_MODE=1 -DARDUINO_USB_CDC_ON_BOOT=1`、`lib_deps = olikraus/U8g2@^2.35.30`（实测 2.36.18）、`monitor_speed=115200`、`monitor_dtr=0`、`monitor_rts=0`。
- 板子：ESP32-C3 Supermini（单核 160MHz、4MB flash），USB-CDC `/dev/ttyACM0`。
- 屏幕已实测点亮：0.42" SSD1306 **72x40**，I2C 0x3C，SDA=GPIO5，SCL=GPIO6。必须沿用：
  - `U8G2_SSD1306_72X40_ER_F_SW_I2C u8g2(U8G2_R0, /*clock=*/6, /*data=*/5, U8X8_PIN_NONE);`
  - `u8g2.setI2CAddress(0x3C << 1);`
  - 边界 x 0..71 / y 0..39，小字体。
- 按钮：**BOOT=GPIO9**（INPUT_PULLUP，按下 LOW，strapping pin，按住上电进下载模式），**RST=硬件复位**。
- 串口采集：`python3 tools/capture_serial.py --port /dev/ttyACM0 --baud 115200 --seconds <n> --out <file>`（**不要**用 `pio device monitor`）。

**关键约束：**
- 烧录/串口串行；同一文件修改串行。
- 自动验收与用户物理确认严格分离：子代理不得代替用户宣称“手机连上热点/网页打开/配网成功/屏幕显示”。
- ESP32-C3 只支持 **2.4GHz** WiFi，页面与提示必须写明。

## 方案

### 配网参数（本计划已定）

| 项 | 取值 | 说明 |
|---|---|---|
| AP SSID | `ESP32-Clock-` + MAC 末 2 字节大写 hex（如 `ESP32-Clock-DCB8`） | 16 字符，避免多设备重名 |
| AP 密码 | `"12345678"`（WPA2） | 常量 `AP_PASS` 可改；空串则开放热点 |
| AP IP | `192.168.4.1`（默认） | 不改 |
| 目标网络 | 用户输入，仅 2.4GHz | 不硬编码 |
| NVS | namespace `wifi`，keys `ssid`/`pass` | 沿用现有 |

选择 WPA2 固定短密码而非开放热点的理由：鸿蒙/Android 对开放热点会弹“不安全/无互联网”提示，且可能继续走移动数据；WPA2 更像正常网络，手机更容易完全切到该 WiFi，从而可靠打开 `192.168.4.1`。该密码只在配网期间短时存在，不是真正的秘密；目标 WiFi 密码永远由用户输入。

### 状态机（非阻塞）

`enum class WifiState { IDLE, CONNECTING, CONNECTED, AP_CONFIG };`（**删除 `SMARTCONFIG`**）

- `setup()`：`WiFi.persistent(false)`；读 NVS。
  - 有凭据 → `CONNECTING`（`WiFi.begin(ssid, pass)`）。
  - 无凭据 → `startApConfig()`。
- `CONNECTING`：连上 → `CONNECTED` + 配置 NTP；15s 超时 → `startApConfig()`（**不再进 SmartConfig**）。
- `CONNECTED`：掉线 → 用 NVS 凭据重连；再超时 → `startApConfig()`。
- `AP_CONFIG`：每轮 loop 调 `server.handleClient()`；不尝试 STA 连接；保存成功后置重启标志。
- `loop()`：`handleButton()` → `handleWifi()` → `handleTime()` → `handleRestart()` → 250ms 刷新显示 → 10s 打印 `[STATUS]` → `delay(5)`。

`startApConfig()` 关键顺序：
```text
WiFi.disconnect(true, true)   // 清掉驱动层旧 STA 配置，避免自动连旧网
WiFi.mode(WIFI_AP_STA)        // 扫描需要 STA 接口；AP 保持可用
WiFi.softAP(apSsid, AP_PASS)
server.begin()
log [WIFI] softap start ssid=... ip=192.168.4.1 ok=<bool>
log [WIFI] web server start http://192.168.4.1
```

### 网页与接口

`WebServer server(80);`，HTML 用 `R"rawliteral(...)"` 原始字符串 + `PROGMEM`（便于 RAM 与验收 grep）：

- `GET /`：先 `WiFi.scanNetworks()`（记录 `[WIFI] scan n=<n>`），渲染表单：
  - `<select name="ssid_sel">`：扫描到的 SSID（对 SSID 做 HTML 转义，跳过空名）。
  - `<input name="ssid">`：手动输入（**优先于**下拉）。
  - `<input name="pass" type="password">`：密码（开放网络可留空）。
  - 提交按钮；页面提示“仅支持 2.4GHz”“设备地址 http://192.168.4.1”。
- `POST /save`：
  - 取 `ssid`（非空则用之，否则 `ssid_sel`），`trim()`；长度 1..32；密码长度必须为 0 或 ≥8，否则返回错误页。
  - `saveWifiCreds(ssid, pass)`；日志 `[WIFI] save ssid=<ssid> passlen=<n>`（**绝不打印密码**）。
  - 返回成功页：“已保存，设备将重启并连接；若连接失败会自动重新开启热点”。
  - 设置 `g_restartAtMs = millis() + 1500`（**不在 handler 内直接 restart**，避免响应被截断）。
- `onNotFound`：简单 404 文本（不做 captive portal）。

### 保存与重启

保存后 1.5s 由 loop 执行 `[WIFI] reboot to connect` → `ESP.restart()`。理由：AP→STA 同进程切换要清理 AP、断开手机、重连、DNS 等，状态多且难测；重启后直接走已验证的 STA 路径，且天然自愈（密码错 → 15s 超时 → 回 AP 模式）。成功页已提示用户。

### 显示（72x40）

- AP 模式覆盖页（5x7 字体，3 行，例）：
  - `SoftAP`
  - `192.168.4.1`
  - `PW:12345678`（若 `AP_PASS` 为空则显示 `no pass`）
  - （SSID 在手机列表中可见，屏幕空间不足可只显示前缀；具体布局执行者在 72x40 内自适应。）
- 状态页第 3 行在 AP 模式显示 `SoftAP`。
- 时间页/状态页、NTP 同步提示保持原有行为。

### 按键

- 短按：翻页（保持）。
- 长按 ≥3000ms（仅运行态）：`clearWifiCreds()` + 日志 `[BTN] long press clear wifi` + `ESP.restart()`（重启后无凭据 → AP 模式；比同进程重进配网更简单）。若当前已在 AP 模式，同样重启。
- 不在上电早期把长按当重配网（GPIO9 strapping）。

### 日志关键字（供验收）

| 标签 | 关键字（示例） |
|---|---|
| `[BOOT]` | `NTP clock`（保留） |
| `[WIFI]` | `no creds`、`creds found ssid=`、`softap start ssid=`、`web server start`、`scan n=`、`save ssid=`、`reboot to connect`、`connecting ssid=`、`connected ip=`、`connect timeout`、`creds cleared` |
| `[TIME]` | `ntp configured`、`synced`、`sync waiting` |
| `[BTN]` | `short press page=`、`long press clear wifi` |
| `[STATUS]` | AP：`wifi=AP_CONFIG ap_ssid=<ssid> ap_ip=192.168.4.1 page=<n> heap=<n>`；STA：`wifi=<STATE> ip=<ip|-> time_synced=<yes|no> page=<n> heap=<n>` |

`[STATUS]` 间隔改为 **10s**，保证 60s 采集窗口内至少出现数次，作为“运行态确实处于 AP 模式”的可靠自动证据。

### 关键取舍

1. **移除 SmartConfig**（而非保留回退）：用户手机无法用 EspTouch，保留只是死代码，还会让状态机出现两条互斥配网路径，增加测试面。SoftAP 网页对所有手机通用。
2. **保存后重启**（而非就地 AP→STA）：状态清理最少、复用已验证 STA 路径、可自愈。代价是多一次重启和手机需重新操作（成功页已说明）。
3. **AP 用 WPA2 固定短密码**：见“配网参数”。若现场鸿蒙对密码输入不便，可把 `AP_PASS` 改成空串（开放热点）作为一行改动，无需改结构。
- **扫描放在打开页面时**（而非后台常扫）：只在用户动作时阻塞 2–4s，可接受；AP 用 `WIFI_AP_STA` 才能扫描。
5. **不拆多文件**：规模小，沿用单 `src/main.cpp`。
6. **不做 captive portal**：避免 `DNSServer` 与多平台探测路径的复杂度。
7. **不改 `platformio.ini`**：`WebServer` 属 core 自带。

## 任务卡

> 所有命令默认在 `/home/pico/文档/默认项目` 执行；需要 pio 时先 `export PATH="$HOME/.local/bin:$PATH"`。烧录/串口必须串行。

### T1 固件改造：SoftAP + WebServer 配网，移除 SmartConfig

- 依赖：无
- 并行组：G1（与 T4 可并行）
- 文件：`src/main.cpp`
- 内容：
  - 保留 OLED SW_I2C 初始化（构造器 + `setI2CAddress(0x3C << 1)`）、NTP（`configTzTime("CST-8", ...)`、`getLocalTime`）、按键去抖、非阻塞 loop 骨架。
  - 新增 `#include <WebServer.h>`；`WebServer server(80);`。
  - AP 常量：`AP_SSID_PREFIX = "ESP32-Clock-"`、`AP_PASS = "12345678"`；`buildApSsid()` 用 `WiFi.macAddress()` 末 2 字节大写 hex。
  - `enum class WifiState { IDLE, CONNECTING, CONNECTED, AP_CONFIG };`，删除 `SMARTCONFIG` 及 `startSmartConfig()`、`smartConfigDone()` 分支。
  - 实现 `startApConfig()`（顺序见“方案”）、`handleRoot()`、`handleSave()`、`onNotFound()`；HTML 用 `R"rawliteral(...)"` + `PROGMEM`；SSID 做 HTML 转义。
  - `handleWifi()`：`AP_CONFIG` 分支调用 `server.handleClient()`；`CONNECTING` 超时 → `startApConfig()`；`CONNECTED` 掉线重连、超时回 AP。
  - `setup()` 先 `WiFi.persistent(false)`。
  - 保存后置 `g_restartAtMs`，loop 中延时重启；长按清凭据后 `ESP.restart()`。
  - 显示：AP 覆盖页 + 状态页 `SoftAP`；`[STATUS]` 每 10s，AP 模式格式含 `wifi=AP_CONFIG ap_ip=192.168.4.1`。
  - 日志标签全部保留。
- 验收：
  ```bash
  set -e
  export PATH="$HOME/.local/bin:$PATH"
  cd /home/pico/文档/默认项目
  test -f src/main.cpp
  grep -q 'U8G2_SSD1306_72X40_ER_F_SW_I2C' src/main.cpp
  grep -q 'setI2CAddress(0x3C << 1)' src/main.cpp
  grep -q '#include <WebServer.h>' src/main.cpp
  grep -q 'WebServer server(80)' src/main.cpp
  grep -q 'softAP' src/main.cpp
  grep -q 'softAPIP' src/main.cpp
  grep -q 'WIFI_AP_STA' src/main.cpp
  grep -q 'scanNetworks' src/main.cpp
  grep -q 'server.on' src/main.cpp
  grep -q 'handleClient' src/main.cpp
  grep -q '192.168.4.1' src/main.cpp
  grep -q 'ESP32-Clock-' src/main.cpp
  grep -q 'name="ssid"' src/main.cpp
  grep -q 'name="pass"' src/main.cpp
  grep -q 'Preferences' src/main.cpp
  grep -q 'configTzTime' src/main.cpp
  grep -q 'CST-8' src/main.cpp
  grep -q 'getLocalTime' src/main.cpp
  grep -q 'BOOT_PIN' src/main.cpp
  grep -q 'INPUT_PULLUP' src/main.cpp
  grep -q 'ESP.restart' src/main.cpp
  grep -q '\[BOOT\]' src/main.cpp
  grep -q '\[WIFI\]' src/main.cpp
  grep -q '\[TIME\]' src/main.cpp
  grep -q '\[BTN\]' src/main.cpp
  grep -q '\[STATUS\]' src/main.cpp
  grep -q 'softap start' src/main.cpp
  grep -q 'wifi=AP_CONFIG' src/main.cpp
  ! grep -q 'beginSmartConfig' src/main.cpp
  ! grep -q 'smartConfigDone' src/main.cpp
  pio run -e esp32c3
  test -s .pio/build/esp32c3/firmware.bin
  echo FW_SOFTAP_BUILD_OK
  ```
  预期退出码 0、编译 SUCCESS、输出 `FW_SOFTAP_BUILD_OK`。
- 边界：不改 `platformio.ini`（如编译确实受阻，需说明理由）；不改 docs/tools；不引入 `DNSServer` 或新库；不做 captive portal；不硬编码目标 WiFi 凭据；不打印密码；不删除日志标签；不改引脚/OLED/NTP 已验证配置。

### T2 上板烧录 + SoftAP 模式串口自动验收 + 物理确认清单

- 依赖：T1
- 并行组：G2（占用板子，串行）
- 文件：不修改源码；日志写 `/tmp/softap_config.log`
- 内容：
  1. `ls -l /dev/ttyACM0` 确认端口。
  2. **清 NVS**（保证走“无凭据→SoftAP”路径）：`pio run -e esp32c3 -t erase --upload-port /dev/ttyACM0`。
  3. 烧录：`pio run -e esp32c3 -t upload --upload-port /dev/ttyACM0`（失败时按住 BOOT 再点 RST 重试一次；仍失败停止回报）。
  4. 采集：`python3 tools/capture_serial.py --port /dev/ttyACM0 --baud 115200 --seconds 60 --out /tmp/softap_config.log`。
  5. 自动检查：
     - 必须：`[STATUS] wifi=AP_CONFIG` 且 `ap_ip=192.168.4.1`（运行态心跳，说明确实进入 AP 模式）。
     - 尽力而为（启动行可能早于采集）：`[WIFI] softap start` / `[WIFI] web server start`。
  6. 输出物理确认清单（需用户确认，子代理不得代替）：
     - [ ] 手机（鸿蒙）能看到并连上热点 `ESP32-Clock-XXXX`（密码 `12345678`）。
     - [ ] 浏览器打开 `http://192.168.4.1` 能看到配网页（SSID 列表/输入框、密码框、提交）。
     - [ ] 选择/输入家里 **2.4GHz** WiFi 并提交，看到“保存成功”页。
     - [ ] 设备重启后能连上目标 WiFi（若密码错或 5GHz，15s 后回到热点）。
     - [ ] 72x40 屏幕显示 AP 提示（含 `192.168.4.1`）。
     - [ ] 短按 BOOT 翻页；长按约 3s 清凭据并回到 AP 模式（`[BTN] long press clear wifi`）。
- 验收（自动部分）：
  ```bash
  set -e
  export PATH="$HOME/.local/bin:$PATH"
  cd /home/pico/文档/默认项目
  ls -l /dev/ttyACM0
  pio run -e esp32c3 -t erase --upload-port /dev/ttyACM0
  pio run -e esp32c3 -t upload --upload-port /dev/ttyACM0
  python3 tools/capture_serial.py --port /dev/ttyACM0 --baud 115200 --seconds 60 --out /tmp/softap_config.log | grep -q 'CAPTURE_DONE'
  grep -Eq '\[STATUS\] wifi=AP_CONFIG' /tmp/softap_config.log
  grep -Eq 'ap_ip=192\.168\.4\.1' /tmp/softap_config.log
  grep -Eq '\[WIFI\].*(softap|web server)' /tmp/softap_config.log || echo 'NOTE: 启动行早于采集，已由 STATUS 心跳覆盖'
  echo FLASH_SOFTAP_AUTO_OK
  ```
  预期退出码 0、输出 `FLASH_SOFTAP_AUTO_OK`。
- 边界：不改源码/配置；不用 `pio device monitor`；自动验收不代表物理项通过；烧录失败只按说明重试一次。

### T3（可选）配网完成后 STA + NTP 采集验收

- 依赖：T2，且**用户已在手机上完成网页配网**
- 并行组：G3（占用板子，串行）
- 文件：不修改源码；日志写 `/tmp/softap_sta.log`
- 内容：
  1. 前置：用户确认已完成配网（否则本卡标记 SKIP，不算失败）。
  2. 采集 90s：`python3 tools/capture_serial.py --port /dev/ttyACM0 --baud 115200 --seconds 90 --out /tmp/softap_sta.log`（如需抓到启动行，可请用户在采集开始 10s 内按一下 RST）。
  3. 自动检查：`[STATUS] wifi=CONNECTED ip=<非->` 必须；`time_synced=yes` 为尽力而为（网络不能上外网时可能没有）。
- 验收：
  ```bash
  set -e
  export PATH="$HOME/.local/bin:$PATH"
  cd /home/pico/文档/默认项目
  python3 tools/capture_serial.py --port /dev/ttyACM0 --baud 115200 --seconds 90 --out /tmp/softap_sta.log | grep -q 'CAPTURE_DONE'
  grep -Eq '\[STATUS\] wifi=CONNECTED ip=[0-9]' /tmp/softap_sta.log
  grep -Eq '\[STATUS\].*time_synced=yes' /tmp/softap_sta.log || echo 'NOTE: NTP 未在窗口内同步（best-effort，检查外网/DNS）'
  echo FLASH_STA_AUTO_OK
  ```
  预期退出码 0、输出 `FLASH_STA_AUTO_OK`（NTP 备注不影响退出码）。
- 边界：不改源码；不代替用户操作手机；未配网时明确 SKIP。

### T4 文档更新：hardware-reference 增加 SoftAP 配网说明

- 依赖：无
- 并行组：G1（与 T1 可并行）
- 文件：`docs/hardware-reference.md`
- 内容：
  - 新增小节（如 `## 8. WiFi 配网（SoftAP 网页配网）`）：说明本项目现用 SoftAP 网页配网，不再使用 SmartConfig/ESPTouch（鸿蒙无法安装 EspTouch）。
  - 写清：热点名 `ESP32-Clock-XXXX`、密码 `12345678`、地址 `http://192.168.4.1`、仅支持 2.4GHz、页面可扫描或手动输入 SSID、提交后保存 NVS 并重启、长按 BOOT 3s 清凭据。
  - 在 §7 已知风险补充：开放/弱密码热点仅在配网期间存在；无互联网时手机可能提示“无法上网”，属正常。
  - 不改屏幕/按键/LED 已实测事实。
- 验收：
  ```bash
  set -e
  cd /home/pico/文档/默认项目
  grep -q 'SoftAP' docs/hardware-reference.md
  grep -q '192.168.4.1' docs/hardware-reference.md
  grep -q 'ESP32-Clock' docs/hardware-reference.md
  grep -q '2.4GHz' docs/hardware-reference.md
  grep -q '配网' docs/hardware-reference.md
  grep -q 'Preferences\|NVS' docs/hardware-reference.md
  echo DOC_SOFTAP_OK
  ```
  预期退出码 0、输出 `DOC_SOFTAP_OK`。
- 边界：不改源码/配置/其他文档；不臆造未实测硬件事实。

## 并行与依赖

- G1：T1（`src/main.cpp`）与 T4（`docs/hardware-reference.md`）文件不重叠，可并行。
- G2：T2 依赖 T1，占用板子。
- G3：T3 依赖 T2 + 用户操作，占用板子。
- T2、T3 不得并发（同一串口/板子）。

## 测试策略

- **静态/编译（T1、T4）**：grep 关键 API/常量/日志标签/HTML 字段 + 反向断言 SmartConfig API 已移除；`pio run -e esp32c3` 产出 `firmware.bin`；文档 grep 新事实。
- **自动上板（T2）**：erase → upload → `capture_serial.py` 60s；以 `[STATUS] wifi=AP_CONFIG ap_ip=192.168.4.1` 心跳作为“运行态进入 AP 模式”的真实证据（启动行可能早于采集，仅尽力而为）。
- **自动上板（T3，可选）**：配网后采集，验证 `[STATUS] wifi=CONNECTED ip=...`；NTP 同步为 best-effort。
- **手工/物理（需用户确认，非自动验收）**：手机连热点、浏览器打开页面、提交配网、屏幕显示、按键翻页/长按、密码错误回退 AP。**自动验收通过 ≠ 物理验证通过。**

## 风险

1. **扫描阻塞**：`WiFi.scanNetworks()` 在打开页面时阻塞 2–4s，期间 loop 暂停（屏幕/按键短暂无响应，AP 客户端可能掉包）。缓解：只在页面请求时扫描；日志 `[WIFI] scan n=`；手动输入不依赖扫描。
2. **手机“无互联网”行为**：鸿蒙/Android 连上无外网热点可能弹提示或保持移动数据，导致打不开 `192.168.4.1`。缓解：AP 用 WPA2；页面/屏幕写明地址；物理清单提示必要时关闭移动数据或选择“继续使用此网络”。
3. **5GHz 误选**：C3 只支持 2.4GHz，扫描列表可能含 5GHz。缓解：页面写“仅支持 2.4GHz”；连接失败 15s 后自动回 AP 重试。
4. **驱动层残留 STA 凭据**：ESP-IDF 自身 NVS 可能自动连旧网，抢占 AP_STA。缓解：`WiFi.persistent(false)` + 进入 AP 前 `WiFi.disconnect(true, true)`；自动验收前 `-t erase`。
5. **AP_STA + 扫描时 AP 抖动**：扫描期间 AP 可能短暂不稳。缓解：页面提示重试；不后台常扫。
6. **GPIO9 strapping**：按住 BOOT 上电会进下载模式，固件看不到。缓解：只在运行态检测长按；文档说明；烧录失败时按 BOOT+RST 重试。
7. **单核资源/响应性**：WebServer 回调与 U8g2 SW_I2C 同在 loop；SW_I2C 位操作耗时。缓解：250ms 刷新、短 handler、HTML 放 PROGMEM、`delay(5)`；WiFi 协议栈在独立任务，通常足够。
8. **保存后重启丢页面**：手机还连着即将消失的 AP。缓解：成功页明确“设备将重启”，1.5s 延迟让响应先送达。
9. **密码错/网络不可达 → 重启循环**：属预期自愈（15s → AP）。日志 `[WIFI] connect timeout`。
10. **`-t erase` 目标差异**：若 PlatformIO 不支持该参数组合，可用 esptool `erase_flash` 或物理长按 BOOT 清凭据；执行者需在回报里说明实际方式。
11. **NVS 写入与断电**：`Preferences.end()` 提交后 1.5s 才重启，窗口足够；异常断电则下次重新配网。

## 回滚

- **源码**：执行前备份 `cp src/main.cpp /tmp/main_smartconfig_backup.cpp`；需要时拷回并重新编译烧录（仓库无 commit，不依赖 git）。
- **固件**：重新烧录上一版 SmartConfig 固件即可恢复。
- **凭据**：`pio run -e esp32c3 -t erase` 或运行时长按 BOOT 3s 清除；也可长按后重启进入 AP 重新配置。
- **文档**：`docs/hardware-reference.md` 手工还原新增小节（无 git 基线）。
- **日志**：`/tmp/softap_config.log`、`/tmp/softap_sta.log` 保留供排查，不删除。
- **现场网络限制无法完成配网**：不阻塞代码交付；以“进入 AP 模式 + 页面可访问”的自动/物理边界回报，说明需用户网络环境配合。
