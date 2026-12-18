# ESP32-C3 Supermini 实验仓库（多项目固件）

基于 **ESP32-C3 Supermini** 的固件与实验代码集合。每个项目独立放在 `projects/` 下，
共享的文档与脚本分别放在 `docs/`、`tools/`。

![开发板实物图](docs/images/board.jpg)

## 硬件简介

- **开发板**：ESP32-C3 Supermini（RISC-V，WiFi + BLE）
- **显示屏**：0.42 寸 SSD1306 OLED，72x40 像素，软件 I2C
  - 地址 `0x3C`，`SDA=GPIO5`，`SCL=GPIO6`
- **按键**：2 个按钮
  - `BOOT` = GPIO9（上拉，按下为低电平）
  - `RST` = 复位
- **板载 LED**：蓝色 LED = `GPIO8`（低电平点亮，支持 PWM 调光）；`PWR` 红色电源灯不可控
- **无线**：支持 WiFi
- **串口**：USB-CDC，设备节点通常为 `/dev/ttyACM0`

## 目录结构

```
.
├── projects/            # 每个项目一个子目录（自带 platformio.ini + src/）
│   └── ntp-clock/
│       ├── platformio.ini
│       └── src/main.cpp
├── docs/                # 跨项目共享的硬件/玩法/计划文档
├── tools/               # 跨项目共享脚本（如串口抓取）
├── README.md
└── .gitignore
```

- `projects/<name>/`：一个项目一个目录，各自包含 `platformio.ini` 与 `src/`，互不干扰。
- `docs/`：共享文档，例如硬件参考、玩法点子、计划。
- `tools/`：共享脚本，例如 `capture_serial.py` 串口日志抓取。

## 项目列表

| 项目 | 说明 |
| --- | --- |
| [`ntp-clock`](projects/ntp-clock) | WiFi NTP 桌面时钟：联网对时后显示时间/日期，支持 SoftAP 网页配网 |

### ntp-clock

- **功能**：连接 WiFi 后通过 NTP 校时，OLED 显示时间（UTC+8）与状态/日期。
- **配网**：首次上电或连不上 WiFi 时开启热点
  - 热点：`ESP32-Clock-XXXX`（XXXX 为 MAC 末两字节）
  - 密码：`12345678`
  - 配网页面：<http://192.168.4.1>（仅支持 2.4GHz WiFi）
- **时区**：UTC+8（`CST-8`）
- **按键**（`BOOT`，GPIO9）：
  - 短按（< 1.5s）：翻页（时间页 ↔ 状态/日期页）
  - 长按（3s）：清除已保存的 WiFi 凭据，重新进入配网

## 快速开始

> `pio` 通常安装在 `~/.local/bin`，如提示找不到命令请先：
> `export PATH="$HOME/.local/bin:$PATH"`

```bash
cd projects/ntp-clock

# 编译
pio run -e esp32c3

# 烧录（USB-CDC 串口）
pio run -e esp32c3 -t upload --upload-port /dev/ttyACM0

# 抓串口日志
python3 ../../tools/capture_serial.py --port /dev/ttyACM0 --baud 115200 --seconds 60 --out /tmp/log.txt
```

## 新项目约定

- 新建项目时，在 `projects/<name>/` 下放置自己的 `platformio.ini` 与 `src/`。
- 可以直接复制 `projects/ntp-clock` 的结构作为模板，再按需修改 `platformio.ini`、`src/`。
- 与具体项目无关的文档放 `docs/`，通用脚本放 `tools/`。

## 文档

- [`docs/hardware-reference.md`](docs/hardware-reference.md)：硬件参考
- [`docs/esp32c3-small-screen-ideas.md`](docs/esp32c3-small-screen-ideas.md)：小屏玩法点子
- [`docs/new-play-ideas.md`](docs/new-play-ideas.md)：新玩法构思
- `docs/plans/`：计划文档
