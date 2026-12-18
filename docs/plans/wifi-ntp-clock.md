# ESP32-C3 0.42" OLED WiFi NTP 桌面时钟（SmartConfig 配网）

## 目标

在现有 ESP32-C3 Supermini + 0.42" SSD1306(72x40, I2C) 硬件上，把探测固件替换为“可日常试水”的 WiFi NTP 桌面时钟：

1. 上电后自动连 WiFi：优先使用 NVS(Preferences) 中已保存的凭据；无凭据/连接失败时进入 SmartConfig(ESPTouch) 配网，屏幕与串口给出明确状态。
2. 配网成功后保存 SSID/密码到 NVS，下次上电自动连接；提供运行时长按 BOOT 清除凭据并重新配网的方式。
3. NTP 同步后按 **UTC+8（北京时间，Asia/Shanghai，无夏令时）** 显示时间；周期性同步，精度“够用即可”。
4. 72x40 OLED 显示极简 UI：至少 2 页，**BOOT(GPIO9) 短按**切换页面；RST 保持硬件复位，不在固件里改用途。
5. 串口输出关键状态日志，便于用 `python3 tools/capture_serial.py` 自动取证。

## 非目标

- 不做天气、MQTT、传感器、Web 服务、BLE、不做云端 API。
- 不引入新库（只用 Arduino-ESP32 内置 `WiFi.h`/`Preferences.h`/`time.h`/`esp_sntp.h` 能力 + 已有 U8g2）。
- 不升级/降级 platform/espressif32、Arduino core、U8g2 版本，不改板型/flash 分区。
- 不改 `tools/capture_serial.py` 的既有行为（除非本计划明确不需要）。
- 不做复杂 UI/动画/多语言字体库；不追求毫秒级时间精度。
- 不把 LED 状态作为硬验收（LED GPIO 未实测确认）。
- 不修改 `opencode-free-call.sh`、`oc_bridge.py`、`OC_BRIDGE_USAGE.md`、`__pycache__/` 等无关文件。

## 现状与约束

**已实测硬件/环境（执行者直接复用）：**
- 目录 `/home/pico/文档/默认项目`，git 仓库（main，**无 commit**，文件 untracked）。**不要用 git diff 作基线判断**。
- PlatformIO Core 6.1.19（`~/.local/bin/pio`，命令前 `export PATH="$HOME/.local/bin:$PATH"`）。`platform = espressif32@6.9.0`，`board = esp32-c3-devkitm-1`，`framework = arduino`，`board_build.flash_mode = dio`，`build_flags = -DARDUINO_USB_MODE=1 -DARDUINO_USB_CDC_ON_BOOT=1`，`lib_deps = olikraus/U8g2@^2.35.30`（实测 2.36.18），`monitor_speed=115200`，`monitor_dtr=0`，`monitor_rts=0`。
- 板子：ESP32-C3 Supermini（rev4，单核 160MHz，4MB flash，MAC 视板子而定），USB-CDC/JTAG 口 `/dev/ttyACM0`（`303a:1001`）。
- 屏幕已实测点亮：0.42" I2C OLED，SSD1306 72x40，地址 `0x3C`，SDA=GPIO5，SCL=GPIO6。**必须沿用已验证驱动方式**：
  - `U8G2_SSD1306_72X40_ER_F_SW_I2C u8g2(U8G2_R0, /*clock=*/6, /*data=*/5, U8X8_PIN_NONE);`（SW_I2C 参数顺序：`rotation, clock, data, reset`）
  - `u8g2.setI2CAddress(0x3C << 1);`（U8g2 用 8-bit 地址）
  - 72x40 边界：x 0..71，y 0..39，字体用小号（`u8g2_font_5x7_tf` / `u8g2_font_6x10_tf` / `u8g2_font_logisoso16_tn` 等按实际宽度验证）。
- 按钮（本次用户确认）：板上两个物理按钮 = **BOOT** 与 **RST**。BOOT 通常为 **GPIO9**（低电平按下，带板载上拉；同时是 strapping pin，按住上电会进入下载模式）。RST 为硬件复位。无其他独立用户按键。
- LED 候选 GPIO 8,2,10,3,7（实测未确认哪个是板载 LED）。WiFi 已实测可扫描到 AP。
- 现有 `src/main.cpp` 为硬件探测固件（含 SW_I2C 经验）；本次将被时钟固件替换。

**关键约束：**
- 串口采集用 `python3 tools/capture_serial.py ...`，不要用 `pio device monitor` 作为主验收手段（非 TTY 下 monitor 易崩溃）。
- 烧录/串口验证必须串行；同一文件修改串行。
- 自动验收与用户物理确认严格分离；子代理不得代替用户宣称“屏幕已显示/配网成功/按键已生效”。

## 方案

### 总体结构

单固件 `src/main.cpp`（Arduino `setup()/loop()`），不拆多文件（本次规模小，避免过度设计）。`platformio.ini` 不改。

状态机（loop 非阻塞轮询，禁止长时间阻塞卡死按键）：
- `BOOTING`：初始化串口/OLED/按钮，显示启动页。
- `WIFI_CONNECTING`：有 NVS 凭据，尝试 STA 连接，显示“WiFi...”+进度/倒计时。
- `SMARTCONFIG`：无凭据或用户触发重配网，`WiFi.beginSmartConfig()` 后轮询 `WiFi.smartConfigDone()`，显示“SmartCfg”提示。
- `TIME_SYNCING`：WiFi 已连，等待 NTP 首次同步，显示“Sync...”
- `RUNNING`：正常运行，周期刷新显示；SNTP 自动周期重同步（由系统维护）。

### WiFi 配网与凭据

- 使用 Arduino-ESP32 API：`WiFi.mode(WIFI_STA)`，`WiFi.beginSmartConfig()`，轮询 `WiFi.smartConfigDone()`，成功后 `WiFi.stopSmartConfig()`。
- 凭据存储：`Preferences`（NVS），namespace 如 `"wifi"`，键 `ssid`/`pass`。配网成功后从 `WiFi.SSID()` / `WiFi.psk()` 读取并保存（注意：SmartConfig 成功后应已连接，SSID/PSK 在 ESP32 Arduino core 可取；若取不到 PSK，则至少保存 SSID 并在日志标注风险/回退策略）。
- 启动策略：若 NVS 有凭据，先 `WiFi.begin(ssid.c_str(), pass.c_str())`，限时等待（建议 15s）；超时则进入 SmartConfig。
- 重配网：运行时检测 BOOT(GPIO9) 长按（>=3000ms，且仅在正常运行态采样），触发清除 NVS wifi 键、`WiFi.disconnect(true, true)`、重启 SmartConfig。**不在上电瞬间采样长按**，避免与下载模式混淆。
- 所有状态通过串口打印关键字：`[WIFI]`（`saved creds found`/`connecting`/`connected ip=`/`connect timeout`/`smartconfig start`/`smartconfig done`/`cleared`）。

### NTP 与时区

- 时区固定 UTC+8 北京时间：`configTzTime("CST-8", "ntp.aliyun.com", "ntp.ntsc.ac.cn", "pool.ntp.org")`。
  - POSIX TZ 规则中 `CST-8` 表示 UTC+8（符号与直觉相反），无 DST；该写法比 `configTime(8*3600,0,...)` 更明确。
- 首次同步：连网后调用 `configTzTime(...)`，轮询 `getLocalTime(&tm, 500)` 直到成功或超时（超时仍进入 RUNNING，但显示未同步状态并继续后台等待 SNTP）。
- 周期同步：`configTzTime`/SNTP 会自动周期重同步；loop 中不做阻塞等待。显示刷新每 250~1000ms 即可。

### 显示与按键

- OLED 初始化固定沿用实测通过参数（见约束）。每次刷新 `clearBuffer()` → 绘制 → `sendBuffer()`。
- 页面（至少 2 页，72x40 极简）：
  - **P0 时间页**：大字显示 `HH:MM`（如 `u8g2_font_logisoso16_tn`，5 字符宽约 60px，高 16px，居中放置）；顶部/底部可放 1 行小字状态（`WiFi`/`SYNC`/日期简写），不得超出 72x40。
  - **P1 状态/日期页**：显示 `MM-DD`/星期或 `YYYY` 简写 + 秒 `SS` 或 IP 尾段/同步状态（小字体多行，如 `6x10`/`5x7`）。具体布局由执行者在 72x40 内自适应，但必须可读且不越界。
  - SmartConfig 状态覆盖显示：配网中显示 `SmartCfg` + 简短提示（如 `ESP-Touch`/`waiting`），不依赖页面切换。
- BOOT(GPIO9)：
  - `pinMode(9, INPUT_PULLUP)`（运行时）。按下=LOW。
  - 去抖 30~50ms；短按（释放后且按下时长 < 1500ms）切换页面，串口打印 `[BTN] page=<n>`。
  - 长按（>=3000ms）触发清除凭据并重配网，串口打印 `[BTN] long-press reconfig`。
  - 只在 `loop()` 运行态检测，不在 bootloader/上电复位阶段做任何动作。

### LED（可选，非验收依赖）

- 代码中允许定义 `LED_PIN`（默认 `-1` 表示禁用），仅当 `LED_PIN >= 0` 时输出：配网中慢闪、已连常亮/灭（任选其一并记录）。
- 不把 8/2/10/3/7 任一值硬编码为“已确认 LED”；如执行者想尝试，只能通过宏/常量显式配置并在日志标明，且不得影响按键/OLED。

### 关键取舍

- **选 SmartConfig(ESPTouch)**：满足“无硬编码 SSID/密码、手机配网”且 Arduino-ESP32 原生支持；不选 SoftAP+Web 配网（代码量更大/需新页面）和硬编码（不满足需求）。
- **选 Preferences(NVS)**：原生、掉电持久、无需文件系统；不选 SPIFFS/LittleFS。
- **选 configTzTime + CST-8**：明确 UTC+8 且无 DST；不选手写偏移加减（易错）。
- **选非阻塞 loop 状态机**：保证 BOOT 短按翻页/长按重配网始终可响应；不选阻塞 `delay` 等待。
- **不改 platformio.ini**：现有依赖与 USB CDC 配置已满足。

## 任务卡

> 所有命令默认在 `/home/pico/文档/默认项目` 执行；命令前先 `export PATH="$HOME/.local/bin:$PATH"`（需要 pio 时）。烧录/串口必须串行。**不要使用 `pio device monitor` 作为验收。**

### T1 更新硬件参考文档：确认 BOOT(GPIO9)/RST 按键事实

- 依赖：无（与 T2 文件不重叠，可并行）
- 文件：`docs/hardware-reference.md`
- 内容：
  - 在“3.4 按钮（候选/待确认）”处更新为已确认事实：板上两个物理按钮 = **BOOT** 和 **RST**。
  - 明确：**BOOT = GPIO9**（按下为低电平，板载上拉；GPIO9 为 ESP32-C3 strapping pin，按住上电进入下载模式）；**RST = 硬件复位按钮**（非 GPIO 输入功能，不由固件读取）。标注“用户实测确认（2026-03-18）/以本板实物为准”。
  - 保留“其他 GPIO 按钮候选仅作历史探测记录、不再作为本板按键事实”的说明；不要删除原候选表但要降级为历史记录/候选说明，避免误导。
  - 同步更新“3. 针脚 / 外设表”总览（若有）与“7. 已知风险 / 待确认项”中关于按钮 GPIO 未确认的条目（改为已确认 BOOT(GPIO9)/RST，补充 strapping 风险）。
  - 不改屏幕/LED/WiFi 已实测事实。
- 验收：
  ```bash
  set -e
  cd /home/pico/文档/默认项目
  grep -q 'BOOT' docs/hardware-reference.md
  grep -q 'GPIO9' docs/hardware-reference.md
  grep -q 'RST' docs/hardware-reference.md
  grep -q 'strapping' docs/hardware-reference.md
  grep -q '用户' docs/hardware-reference.md
  echo DOC_BTN_OK
  ```
  预期退出码 0，输出 `DOC_BTN_OK`。
- 边界：不要修改 `src/main.cpp`、`platformio.ini`、`tools/`、`docs/plans/` 之外的计划文件；不要臆造未实测的 LED GPIO。

### T2 实现 WiFi SmartConfig + NVS + NTP 时钟固件（含编译验收）

- 依赖：无（与 T1 文件不重叠，可并行；但不得与 T3 并发）
- 文件：`src/main.cpp`（允许为编译通过做最小必要修改；本卡预期主要改这里）
- 内容：
  - 用时钟固件替换现有探测逻辑，保留已验证 OLED SW_I2C 初始化：`U8G2_SSD1306_72X40_ER_F_SW_I2C(U8G2_R0, /*clock=*/6, /*data=*/5, U8X8_PIN_NONE)` + `setI2CAddress(0x3C<<1)`。
  - 实现 WiFi：优先读 NVS(`Preferences` namespace `wifi`, keys `ssid`/`pass`)；有凭据则 STA 连接（超时 15s）；无凭据或失败则 `WiFi.mode(WIFI_STA); WiFi.beginSmartConfig();` 进入 SmartConfig，轮询 `WiFi.smartConfigDone()`；成功后保存凭据并 `WiFi.stopSmartConfig()`。串口打印 `[WIFI]` 状态（含 `smartconfig start`/`smartconfig done`/`connected ip=`/`connect timeout`/`creds saved`/`creds cleared`）。
  - 实现 NTP：`configTzTime("CST-8", "ntp.aliyun.com", "ntp.ntsc.ac.cn", "pool.ntp.org")`；用 `getLocalTime()` 判断同步状态。串口打印 `[TIME] synced` / `[TIME] sync timeout`。
  - 实现显示：72x40 极简两页。P0 时间页显示 `HH:MM`；P1 状态页显示日期/秒/同步或 IP 简要。未配网显示 `SmartCfg`/等待；未同步显示 `Sync...`。布局必须在 72x40 内。
  - 实现 BOOT(GPIO9) 按键：`INPUT_PULLUP`，去抖，短按切页（>=2页循环），长按(>=3000ms)清凭据并重进 SmartConfig。串口打印 `[BTN] short press page=<n>` / `[BTN] long press clear wifi`。
  - 主循环非阻塞：用 `millis()` 调度刷新/按键/状态机；避免长 `delay`。每 20s 打印 `[STATUS]` 摘要（wifi 状态、time synced 与否、当前页）。
  - LED 可选：仅当 `#define LED_PIN <n>` 且 `n>=0` 时启用；默认 `-1` 不启用。不得影响核心功能。
  - 保留/使用已有 `platformio.ini` 配置，不引入新 lib_dep。
  - 启动时串口打印一行 `[BOOT] NTP clock`（含芯片/版本等简要信息均可），作为日志存活标记。
- 验收：
  ```bash
  set -e
  export PATH="$HOME/.local/bin:$PATH"
  cd /home/pico/文档/默认项目
  test -f src/main.cpp
  grep -q 'U8G2_SSD1306_72X40_ER_F_SW_I2C' src/main.cpp
  grep -q 'setI2CAddress(0x3C << 1)' src/main.cpp
  grep -q 'beginSmartConfig' src/main.cpp
  grep -q 'smartConfigDone' src/main.cpp
  grep -q 'Preferences' src/main.cpp
  grep -q 'configTzTime' src/main.cpp
  grep -q 'CST-8' src/main.cpp
  grep -q 'getLocalTime' src/main.cpp
  grep -q 'GPIO_NUM_9\|BOOT_PIN\|BUTTON_PIN\|pinMode(9' src/main.cpp
  grep -q 'INPUT_PULLUP' src/main.cpp
  grep -q '\[BOOT\]' src/main.cpp
  grep -q '\[WIFI\]' src/main.cpp
  grep -q '\[TIME\]' src/main.cpp
  grep -q '\[BTN\]' src/main.cpp
  grep -q '\[STATUS\]' src/main.cpp
  pio run -e esp32c3
  test -s .pio/build/esp32c3/firmware.bin
  echo FW_BUILD_OK
  ```
  预期退出码 0，编译 SUCCESS，输出 `FW_BUILD_OK`。
- 边界：不要改 `platformio.ini`（除非编译阻塞且有明确理由，需在回报中说明）；不要改 `docs/hardware-reference.md`；不要引入新库；不要实现天气/MQTT/传感器/WebServer；不要把 LED 设为硬依赖。

### T3 烧录 + 串口自动验收 + 物理确认清单

- 依赖：T2
- 文件：不修改源码；日志写入 `/tmp/wifi_ntp_clock.log`
- 内容：
  1. 确认端口：`ls -l /dev/ttyACM0`（若变化则记录实际端口）。
  2. 烧录：`pio run -e esp32c3 -t upload --upload-port /dev/ttyACM0`。若自动进下载模式失败，按住 BOOT(GPIO9) 再点按 RST 后重试一次；仍失败停止回报，不强刷。
  3. 串口采集（主验收手段）：`python3 tools/capture_serial.py --port /dev/ttyACM0 --baud 115200 --seconds 60 --out /tmp/wifi_ntp_clock.log`。不要用 `pio device monitor`。
  4. 自动验收检查日志关键字（见下）。注意首刷设备通常无 NVS 凭据，会进入 SmartConfig 等待，这是预期路径。
  5. 输出**物理确认清单**（需用户确认，子代理不得代替）：
     - [ ] 屏幕点亮且显示 SmartConfig 等待提示（如 `SmartCfg`/`waiting`）或已连接状态（若已有凭据）。
     - [ ] 手机使用 ESPTouch/SmartConfig（如 EspTouch App）在 2.4GHz WiFi 下发起配网后，串口出现 `[WIFI] smartconfig done`/`connected ip=`，屏幕进入时间同步/时间显示。
     - [ ] NTP 同步后屏幕显示北京时间（UTC+8）`HH:MM`，分钟级可更新。
     - [ ] 短按 BOOT(GPIO9) 可在时间页/状态页之间切换（串口有 `[BTN] short press page=`）。
     - [ ] （可选）长按 BOOT(GPIO9) 约 3 秒触发清凭据并重新进入 SmartConfig（串口有 `[BTN] long press clear wifi`）。
     - [ ] RST 按下后设备硬件复位重启（预期行为）。
     - [ ] LED 指示（如启用）是否符合预期（非硬验收，GPIO 未确认）。
- 验收（自动部分）：
  ```bash
  set -e
  export PATH="$HOME/.local/bin:$PATH"
  cd /home/pico/文档/默认项目
  ls -l /dev/ttyACM0
  pio run -e esp32c3 -t upload --upload-port /dev/ttyACM0
  python3 tools/capture_serial.py --port /dev/ttyACM0 --baud 115200 --seconds 60 --out /tmp/wifi_ntp_clock.log | grep -q 'CAPTURE_DONE'
  grep -q '\[BOOT\]' /tmp/wifi_ntp_clock.log
  grep -Eq '\[WIFI\].*(smartconfig|connecting|connected|saved|no creds|timeout)' /tmp/wifi_ntp_clock.log
  grep -q '\[STATUS\]' /tmp/wifi_ntp_clock.log
  echo FLASH_LOG_AUTO_OK
  ```
  预期退出码 0，输出 `FLASH_LOG_AUTO_OK`。**注意**：`[TIME] synced` 与页面切换日志可能因未配网/未按键而缺失——这不代表失败，属于物理确认项。
- 边界：不改源码/配置；不使用 `pio device monitor`；不在自动验收中宣称物理确认通过；若烧录失败按风险说明处理一次后停止回报。

## 测试策略

- **单元/静态（T1/T2，本卡即时）**：
  - T1：`grep` 文档关键事实（BOOT/GPIO9/RST/strapping/用户确认）。
  - T2：`grep` 关键 API/符号（SW_I2C 构造、`0x3C<<1`、SmartConfig、Preferences、configTzTime/CST-8、getLocalTime、GPIO9/INPUT_PULLUP、日志关键字）+ `pio run -e esp32c3` 编译产出 `firmware.bin`。真实检查对象为 `src/main.cpp` 与构建产物。
- **集成/自动上板（T3）**：
  - 真实烧录到 `/dev/ttyACM0`。
  - `python3 tools/capture_serial.py` 采集 `/tmp/wifi_ntp_clock.log`。
  - `grep` 验证启动/ WiFi 状态机/STATUS 心跳关键字存在。接受“首刷无凭据进入 SmartConfig”等待路径。
- **手工/物理验证（需用户确认，非自动验收）**：
  - 屏幕实际显示（SmartConfig 提示 / 时间页 HH:MM / 状态页）。
  - 手机 ESPTouch 配网成功。
  - NTP 同步后北京时间正确。
  - BOOT 短按翻页、长按重配网（可选）、RST 硬件复位。
  - LED（如启用）行为。
  - 自动验收通过 ≠ 物理验证通过。

## 风险

1. **GPIO9 是 strapping pin**：BOOT(GPIO9) 按住上电会进入下载模式；运行时读取虽可行，但用户可能误操作。缓解：仅运行时检测长按；文档/串口提示“长按3秒清除配网（运行中）”；不在启动早期把长按当重配网。
2. **SmartConfig 兼容性**：ESPTouch 依赖 2.4GHz WiFi，手机/路由器/AP 隔离可能导致失败；不同手机 App 版本行为不一。缓解：串口打印明确状态；超时后保持 SmartConfig 等待并允许长按重试；不阻塞按键。
3. **`WiFi.psk()` 取值**：SmartConfig 成功后部分 core 版本 `psk()` 可能为空。缓解：保存前检查，若为空则保存 SSID 并记录 `[WIFI] psk empty`，下次连接可能失败并回落到 SmartConfig（可接受的试水行为）。
4. **NTP 超时/无网**：首次同步可能失败。缓解：`getLocalTime` 带超时，超时后进入 RUNNING 显示“未同步”状态，SNTP 后台继续尝试；不阻塞 UI。
5. **时区符号混淆**：POSIX TZ `CST-8` = UTC+8（不是 UTC-8）。缓解：计划与代码注释都写明。
6. **72x40 显示拥挤**：字体过大越界。缓解：使用小字体/已验证字号，坐标限制 0..71/0..39；验收包含编译通过，物理确认看可读性。
7. **阻塞导致按键失效**：若用 delay 等待 WiFi/NTP，会错过短按。缓解：状态机 + `millis()` 非阻塞轮询。
8. **串口/烧录占用**：`/dev/ttyACM0` 被占用会失败。缓解：先 `ls -l` 确认，采集前不跑 monitor，烧录/采集串行。
9. **LED GPIO 未确认**：误选引脚可能影响 I2C/按键。缓解：默认 `LED_PIN=-1` 禁用；不作为验收。

## 回滚

- 代码回滚：`src/main.cpp` 可恢复为当前探测固件版本（仓库当前无 commit，执行前建议执行者先 `cp src/main.cpp /tmp/main_probe_backup.cpp` 备份；本计划不要求提交）。
- 文档回滚：`docs/hardware-reference.md` 可用 git/手工还原按钮小节。
- 配网凭据回滚：设备侧可通过 BOOT 长按（若已实现）清除 NVS wifi 凭据；或重新烧录后用串口观察进入 SmartConfig。
- 固件回滚：重新编译/烧录上一版 probe 固件即可恢复硬件探测功能。
- 日志：`/tmp/wifi_ntp_clock.log` 保留供排查，不删除。
- 若 SmartConfig/NTP 无法在现场网络完成：不阻塞代码交付；以串口进入 SmartConfig 状态 + 屏幕提示作为自动/物理边界，向用户回报网络环境限制。
