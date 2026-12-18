# ESP32-C3 Supermini 硬件参考（实测版）

> 本文档基于**已实测通过**的固件/串口事实整理。未实测项会明确标注“候选/待确认”，请勿当作已确认结论。

## 1. 项目概览

本项目是面向 **ESP32-C3 Supermini + 0.42 寸 I2C OLED（72x40）+ 2 个物理按钮（BOOT + RST）+ 1 个板载 LED + WiFi** 的硬件探测/验证固件（PlatformIO + Arduino），用于确认引脚、屏幕驱动与基础外设可用性。

## 2. 板卡与芯片（实测）

![开发板实物图](images/board.jpg)

| 项目 | 实测值 |
|---|---|
| 板卡 | ESP32-C3 Supermini |
| 芯片 | ESP32-C3（实测 `rev 4`） |
| CPU | 单核 160 MHz |
| Flash | 4 MB |
| MAC | `d4:05:92:e6:dc:b8` |
| USB-CDC/JTAG 口 | `/dev/ttyACM0`（Espressif `303a:1001`） |
| 串口波特率 | 115200 |

> 说明：`MAC`、`rev`、`flash`、`CPU` 来自实测串口输出/探测结果；不同板子 MAC 不同，属正常现象。

## 3. 针脚 / 外设表

### 3.0 速查表（关键外设）

| 功能 | 引脚 | 状态 | 备注 |
|---|---|---|---|
| OLED SDA | **GPIO5** | ✅ 实测 | I2C 数据 |
| OLED SCL | **GPIO6** | ✅ 实测 | I2C 时钟 |
| BOOT 按钮 | **GPIO9** | ✅ 用户确认 | INPUT_PULLUP，按下为低；strapping pin |
| RST 按钮 | EN（复位） | ✅ 用户确认 | 硬件复位，非 GPIO 输入 |
| 蓝色 LED | **GPIO8** | ✅ 用户目视确认 | 低电平点亮，支持 PWM；strapping pin |
| USB-CDC 串口 | GPIO18 / GPIO19 | 代码约定 | USB D-/D+，`/dev/ttyACM0` |
| UART0 | GPIO20 / GPIO21 | 代码约定 | 保留，勿作他用 |
| SPI Flash | GPIO11–GPIO17 | 芯片内部 | 不可用作普通 IO |

> 说明：表中“用户确认”来自实物观察/操作（2026-12-18）；“代码约定”来自 Arduino-ESP32 的默认映射。板子两侧排针的丝印编号与 GPIO 的完整对应关系尚未逐一实测，如需外接扩展请先核对丝印与本文档。

### 3.1 I2C OLED 屏幕（已实测）

| 信号 | GPIO | 状态 | 备注 |
|---|---:|---|---|
| SDA | **GPIO5** | ✅ 已实测点亮 | I2C 数据线 |
| SCL | **GPIO6** | ✅ 已实测点亮 | I2C 时钟线 |
| I2C 地址（7-bit） | **0x3C** | ✅ 已实测 ACK | U8g2 使用 8-bit 地址时需写 `0x3C << 1` |
| Reset | `U8X8_PIN_NONE` | ✅ 实测配置 | 无独立复位脚 |

### 3.2 I2C 候选扫描对（代码配置，按扫描顺序）

代码会按以下顺序尝试 I2C 引脚对，扫描地址范围 `0x08..0x77`：

1. `{5, 6}`（✅ 实测命中）
2. `{8, 9}`
3. `{4, 5}`
4. `{6, 7}`
5. `{2, 3}`
6. `{3, 4}`

### 3.3 板载 LED（已确认）

> 状态：**已确认（用户目视确认，2026-12-18）**。

| 灯 | GPIO | 极性 | 调光 | 备注 |
|---|---|---|---|---|
| 蓝色 LED | **GPIO8** | **低电平点亮（active LOW）** | ✅ 支持 PWM（`analogWrite`） | 单色，非可寻址彩灯；平时不亮，上电时可能闪一下 |
| 电源红灯（PWR） | — | — | ❌ | 电源直连，上电常亮，**固件不可控** |

> ⚠️ GPIO8 是 ESP32-C3 的 strapping pin（启动时需高电平）：固件必须在启动早期先 `pinMode(OUTPUT); digitalWrite(HIGH)` 熄灭，绝不能在启动阶段拉低，否则可能进不了正常启动。
>
> 早期代码曾用候选列表 `8, 2, 10, 3, 7` 做扫描，现已确认只有 GPIO8 是板载蓝灯，其余仅为历史探测记录。

### 3.4 按钮（已确认）

> 状态：**已确认（用户实测确认，2026-03-18；以本板实物为准）**。

| 项目 | 值 | 状态/备注 |
|---|---|---|
| 物理按钮 | **BOOT** + **RST**（共 2 个） | ✅ 用户实测确认（2026-03-18） |
| BOOT | **GPIO9** | 按下为低电平（LOW），板载上拉；**GPIO9 为 ESP32-C3 strapping pin**，按住 BOOT 上电会进入下载模式（strapping 风险） |
| RST | **硬件复位按钮** | 非 GPIO 输入功能，**不由固件读取**；按下触发芯片复位 |

**历史探测候选记录（不再作为本板按键事实）：**

- 固件早期探测曾使用候选 GPIO 列表 `0, 1, 2, 3, 4, 5, 6, 7, 9, 10`（`INPUT_PULLUP`，按下为低，40 ms 软件去抖）做扫描确认；该列表仅为历史探测记录，**不代表除 BOOT(GPIO9) 外的其他按钮 GPIO 已确认**。

### 3.5 排针引出（用户确认，2026-12-18）

板子两侧排针引出的丝印为：**0–10、5V、GD、3V、RX、TX**。

| 丝印 | 对应 | 备注 |
|---|---|---|
| `0`–`10` | GPIO0–GPIO10 | 其中 5/6 已被 OLED 占用；8 为蓝灯；9 为 BOOT |
| `5V` | 5V 电源 | USB 供电 |
| `3V` | 3V3 电源 | 板载 LDO 输出 |
| `GD` | GND | 地 |
| `RX` | GPIO20 | UART0 RX（Arduino-ESP32 默认） |
| `TX` | GPIO21 | UART0 TX（Arduino-ESP32 默认） |

> ⚠️ 使用注意：
> - **GPIO5/GPIO6 已被 OLED 占用**，外接设备前确认不冲突。
> - **GPIO8（蓝灯）与 GPIO9（BOOT）是 strapping pin**，上电时被外部电路拉低可能导致无法正常启动或进入下载模式。
> - GPIO18/19 为 USB，GPIO11–17 为 Flash，未引出到排针。
> - 丝印编号（0–10 / RX / TX）到 GPIO 的对应目前是**按常见设计推断**（用户报告了丝印内容，但未逐针测量）；如需精确对应，可用“逐 GPIO 输出方波 + 万用表测量排针”的方式校验。

### 3.5 保留/避开引脚（代码约定）

| GPIO | 用途/原因 | 状态 |
|---|---|---|
| GPIO18 / GPIO19 | USB（D-/D+），不作为按钮候选 | 代码明确避开 |
| GPIO20 / GPIO21 | UART0，默认不作为按钮候选 | 代码明确避开 |
| Flash 相关引脚 | 不作为按钮候选 | 代码明确避开（具体由板载封装决定） |

> 风险提示：ESP32-C3 不同 Supermini 批次丝印与引脚可用性可能略有差异；最终以实测为准。

## 4. 屏幕规格与驱动方法

### 4.1 已实测屏幕规格

| 项目 | 实测值 |
|---|---|
| 尺寸 | 0.42 寸 OLED |
| 分辨率 | **72 x 40** 像素 |
| 控制器 | **SSD1306** |
| 接口 | I2C |
| I2C 地址（7-bit） | **0x3C** |
| 实测显示 | 用户目视确认正常，显示 `0x3C OK` + 小图形（72x40 边界内） |

### 4.2 U8g2 驱动方式（实测可用）

- 库：`olikraus/U8g2`（`platformio.ini` 声明 `^2.35.30`，实测解析为 `2.36.18`）
- 构造（**软件 I2C / F_SW_I2C**，实测通过）：

```cpp
#include <U8g2lib.h>

// 注意：SW_I2C 构造参数顺序是 (rotation, clock, data, reset)
// clock = SCL = GPIO6, data = SDA = GPIO5
static U8G2_SSD1306_72X40_ER_F_SW_I2C u8g2(
    U8G2_R0,
    /* clock=SCL */ 6,
    /* data=SDA  */ 5,
    /* reset     */ U8X8_PIN_NONE);

void setup() {
  u8g2.setI2CAddress(0x3C << 1); // U8g2 使用 8-bit I2C 地址
  u8g2.begin();
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_5x7_tf);
  u8g2.drawStr(0, 8, "0x3C OK");
  u8g2.drawFrame(0, 12, 36, 7);   // 72x40 边界内
  u8g2.drawBox(1, 13, 18, 5);
  u8g2.sendBuffer();
}
```

### 4.3 关键坑与注意事项

- **SW_I2C 参数顺序是 `(rotation, clock, data, reset)`**：即 `(R, SCL, SDA, RESET)`，与 HW_I2C 常见习惯不同，**不要把 SDA/SCL 写反**。
- **为什么不用 HW_I2C**：实测 HW_I2C 方案曾因重置 Wire 默认引脚导致 `begin()` 卡死；SW_I2C（bit-bang）可避开该问题。
- **地址格式**：总线扫描/串口日志用 7-bit（`0x3C`）；U8g2 `setI2CAddress()` 要传 8-bit（`0x3C << 1`）。
- **性能**：SW_I2C bit-bang 比硬件 I2C 慢，但对于 72x40 小屏刷新足够。
- **显示边界**：所有绘制坐标必须控制在 `0..71`（x）和 `0..39`（y）内；字体要选小号（如 `u8g2_font_5x7_tf`），避免越界/裁切。
- **面板差异风险**：不同 0.42" 面板可能实际是 64x32、或存在列偏移/页面偏移差异；若出现偏移/花屏，需要针对具体面板调整构造器或偏移参数（本次实测为 72x40 SSD1306 正常）。

### 4.4 初始化流程要点（对应实测固件）

1. 按候选对扫描 I2C（`Wire.begin(sda, scl)` + `Wire.endTransmission()`），记录 ACK 地址。
2. 识别到 OLED 候选地址（`0x3C/0x3D`）后，记录该对引脚。
3. 使用 **F_SW_I2C** 构造器初始化 SSD1306 72x40（必要时可回退尝试 64x32/128x32/128x64/SH1106）。
4. `setI2CAddress(addr7 << 1)` → `begin()` → 绘制最小标记 → `sendBuffer()`。

## 5. 构建 / 烧录 / 串口采集命令

以下命令均在项目根目录执行（可直接复制）：

```bash
# 进入项目
cd "/home/pico/文档/默认项目"

# 构建（仅编译）
export PATH="$HOME/.local/bin:$PATH" && pio run -e esp32c3

# 烧录（实测端口 /dev/ttyACM0）
export PATH="$HOME/.local/bin:$PATH" && pio run -e esp32c3 -t upload --upload-port /dev/ttyACM0

# 串口日志采集（推荐：避开 pio device monitor 在非 TTY 重定向下的 termios 崩溃）
python3 tools/capture_serial.py --port /dev/ttyACM0 --baud 115200 --seconds 60 --out /tmp/esp32c3_serial.log
```

### PlatformIO 关键配置（`platformio.ini`）

```ini
[env:esp32c3]
platform = espressif32@6.9.0
board = esp32-c3-devkitm-1
framework = arduino
board_build.flash_mode = dio
build_flags =
    -DARDUINO_USB_MODE=1
    -DARDUINO_USB_CDC_ON_BOOT=1
lib_deps =
    olikraus/U8g2@^2.35.30
monitor_speed = 115200
monitor_dtr = 0
monitor_rts = 0
```

> 实测环境：PlatformIO Core `6.1.19`。

## 6. 故障排查要点

| 现象 | 可能原因 | 处理方法 |
|---|---|---|
| OLED 初始化时 `begin()` 卡死 | HW_I2C 路径重置了 Wire 默认引脚/与板子引脚映射冲突 | 改用 **F_SW_I2C**（软件 I2C）构造器，并显式指定 `clock=SCL, data=SDA` |
| 屏幕不亮但 I2C 有 ACK | 构造器尺寸/控制器不匹配，或列偏移差异 | 确认是 `SSD1306 72x40`；必要时尝试 64x32/128x32/128x64/SH1106 备选；检查 72x40 偏移 |
| 显示内容错位/被裁切 | 超出 72x40 边界或字体过大 | 坐标限制在 72x40 内，使用小字体（如 `5x7`） |
| `pio device monitor` 在重定向/非 TTY 时崩溃（termios 错误） | PlatformIO monitor 对非 TTY 输出处理问题 | 使用 `python3 tools/capture_serial.py ...` 采集日志 |
| 找不到串口 `/dev/ttyACM0` | 端口枚举变化、线缆/模式问题 | 检查 `ls /dev/ttyACM* /dev/ttyUSB*`；确认 USB 数据线；必要时重插并查看 `dmesg` |
| 烧录后无日志 | USB-CDC 枚举时序问题 | 固件已做 3 秒内等待 Serial 枚举；采集脚本会拉低 DTR/RTS 避免干扰；稍等后看 `[SUMMARY]` 周期输出 |
| 按钮/LED 无反应 | LED 实际 GPIO 与候选不一致；或误把 RST 当作可读 GPIO 按钮 | LED 以实测为准（观察闪烁序列）；本板按钮已确认 BOOT=GPIO9（按下为低，可看 `[BTN] GPIOx pressed` 日志），RST 为硬件复位键不由固件读取 |
| I2C 扫描无设备 | 接线/供电/上拉问题，或引脚对不对 | 对照候选对 `{5,6}...` 检查 SDA/SCL 是否接反；确认 3.3V/GND 共地；检查模块是否自带上拉 |

## 7. WiFi 配网（SoftAP 网页配网）

设备在**没有已保存 WiFi 凭据**时会开启配网热点（SoftAP），用手机浏览器即可完成配网，无需额外 App。

| 项目 | 值 |
|---|---|
| 热点名（SSID） | `ESP32-Clock-XXXX`（`XXXX` 为 MAC 末 2 字节） |
| 热点密码 | `12345678` |
| 配网页面地址 | `http://192.168.4.1` |
| 支持频段 | **仅 2.4GHz** WiFi（不支持 5GHz） |

配网步骤：

1. 手机连接热点 `ESP32-Clock-XXXX`，密码 `12345678`。
2. 打开手机浏览器，访问 `http://192.168.4.1`。
3. 页面可**扫描周边 WiFi**，也可**手动输入 SSID** 并填写密码。
4. 提交后凭据保存到 **NVS（Preferences）**，设备**自动重启并连接**该 WiFi。

提示与注意事项：

- 配网热点**没有互联网**，手机提示“无互联网连接”属正常现象，选择**保持连接**即可继续访问 `http://192.168.4.1`。
- 需要重新配网时，**长按 BOOT（GPIO9）约 3 秒**可清除已保存凭据，设备重新进入配网模式。

## 8. 已知风险 / 待确认项

- **LED（已确认）**：蓝色 LED = **GPIO8，低电平点亮，支持 PWM 调光**（用户目视确认，2026-12-18）；PWR 红灯为电源直连不可控。GPIO8 为 strapping pin，驱动前需先置高电平。
- **按钮（已确认）**：板上两个物理按钮为 **BOOT + RST**；BOOT = **GPIO9**（按下为低电平，板载上拉；GPIO9 为 ESP32-C3 strapping pin，按住 BOOT 上电会进入下载模式，存在 strapping 风险）；RST = **硬件复位按钮**（非 GPIO 输入功能，不由固件读取）。以上为用户实测确认（2026-03-18），以本板实物为准。
- **屏幕面板兼容性**：本次实测为 SSD1306 72x40 @0x3C；其他 0.42" 面板可能存在控制器/偏移差异。
- **SW_I2C 速度**：bit-bang 较慢，72x40 足够；若后续做高频刷新动画需评估。
- **鸿蒙手机配网提示**：HarmonyOS 手机连接无互联网的配网热点时可能弹出提示，需选择**保持连接**，否则无法打开 `http://192.168.4.1` 完成配网。
- **仓库卫生**：仓库内存在与环境无关的文件，**不要 `git add -A`**，只提交明确相关的文件。
