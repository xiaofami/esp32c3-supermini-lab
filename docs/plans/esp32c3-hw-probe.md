# ESP32-C3 Supermini 硬件探测固件 + 0.42 寸 OLED 小屏玩法清单

## 目标

在空目录 `/home/pico/文档/默认项目` 中建立可复现的 PlatformIO 工程，编译并烧录一个“硬件探测固件”到已连接的 ESP32-C3 Supermini 类开发板，通过串口（以及识别到的 I2C OLED 屏幕）输出：

1. 芯片信息：型号、修订、核心/主频、flash 大小、可用内存、MAC。
2. I2C 扫描：遍历 `0x08–0x77`，列出应答地址；重点识别 `0x3C/0x3D`（0.42 寸 SSD1306 OLED 常见地址为 `0x3D`，也有 `0x3C`）。
3. OLED 探测：按 **0.42 寸小屏**适配，优先尝试 **SSD1306 72×40**、**SSD1306 64×32**，再以 SSD1306 128×32、SSD1306 128×64、SH1106 128×64 作为兼容回退；成功后在极小屏上显示极简内容（地址短标如 `0x3D OK` + 简单图形，避免文字溢出）。
4. 按钮引脚探测：对候选 GPIO 设 `INPUT_PULLUP` 轮询，串口提示用户依次按下两个按钮并输出对应 GPIO。
5. LED 引脚探测：依次闪烁常见板载 LED 引脚（GPIO8/GPIO2/GPIO10），让用户确认哪个是板载灯。
6. WiFi 能力自检：执行一次 WiFi 扫描并打印附近 AP 数量，验证 2.4GHz WiFi 可用。

同时产出 `docs/esp32c3-small-screen-ideas.md`，**基于 0.42 寸 72×40（或 64×32）极小单色屏**重新评估玩法：列出 6–10 个适合极简信息/状态显示、表情脸、进度条、计时器、短文本、传感器/网络状态等点子，并说明交互映射；明确排除贪吃蛇/俄罗斯方块等复杂游戏画面。

## 非目标

- 不做完整游戏、电子宠物、天气时钟等“玩法固件”的实现。
- 不实现复杂图形游戏画面；玩法清单要明确说明 72×40 小屏的局限。
- 不做 SPI TFT（ST7735 等）驱动；若探测不到 I2C OLED，只记录现象并提示后续单独处理。
- 不连接/保存 WiFi 凭据，不做联网 API 请求，不配网。
- 不修改系统级环境（不用 sudo 安装系统包），不升级无关依赖，不改技术栈。
- 不写 CI 配置，不做自动化测试框架。

## 现状与约束

- 工作目录 `/home/pico/文档/默认项目` 当前为空，**不是 git 仓库**；本次需要先 `git init`（由执行者完成）。
- 当前没有 ESP32 工具链：`idf.py`、`esptool.py`、`platformio`/`pio`、`arduino-cli` 均缺失。
- 可用工具：`pip3`/`pip`、`curl`、`wget`、`git`、Python 3.8.10；联网可用；内存 15Gi、磁盘剩余 115G。
- 开发板已连接：`/dev/ttyACM0` 权限 `crw-rw-rw-`，无需 dialout 组。`dmesg` 信息：`idVendor=303a idProduct=1001`，Manufacturer=Espressif，Product=`USB JTAG/serial debug unit`，SerialNumber=`D4:05:92:E6:DC:B8`。这是 ESP32-C3 的 USB-CDC/JTAG 直连，esptool 通常可自动进入下载模式。
- 板载资源：LED、2 个按钮、WiFi；屏幕为 **0.42 寸 OLED**（用户已更正），通常 **72×40 像素**（部分为 **64×32**），I2C 接口，驱动多为 SSD1306，地址常见 `0x3D`（也有 `0x3C`）。极小分辨率，单屏只能放 1 行短文本/小图形，不能按 1.x 寸 128×64 的多行 UI 来规划。
- 板型按 ESP32-C3 Supermini 常见规格处理：4MB flash、无 PSRAM，PlatformIO board 用 `esp32-c3-devkitm-1`。

## 方案

### 技术栈选择

**PlatformIO Core（pip 安装，Python 3.8 兼容）+ Arduino framework for ESP32-C3。**

- 理由：命令行友好、单一工具完成依赖解析/编译/烧录/串口监视；Arduino API 对 `Wire`、`WiFi`、`GPIO` 封装少代码，适合一次性探测固件；pip 安装最轻量。
- 对比 ESP-IDF：官方且底层，但安装体积/时间更大、工程与组件配置更重、编译更慢，对“探测 + 打印”属于过度设计。
- 对比 MicroPython：需要先烧预编译固件并手动管理 OLED 驱动，I2C/GPIO 探测代码与库依赖不一定更省事，且与“探测固件”的二进制交付形态不一致。
- 对比 Arduino IDE：GUI 不利于 CLI 复现和自动验收。

PlatformIO 配置基线（任务 T3 落地）：

- `platform = espressif32@6.9.0`（固定可复现版本；若下载失败按 T4 规则最小处理，不盲目升级）。
- `board = esp32-c3-devkitm-1`、`framework = arduino`。
- `board_build.flash_mode = dio`：规避部分 Supermini 板 QIO 启动异常。
- `build_flags = -DARDUINO_USB_MODE=1 -DARDUINO_USB_CDC_ON_BOOT=1`：让 `Serial` 走板载 USB-CDC/JTAG（否则可能输出到 UART0 看不到）。
- `monitor_speed = 115200`、`monitor_dtr = 0`、`monitor_rts = 0`：避免串口监视器打开时 DTR/RTS 干扰板子复位/启动。
- 显示库用 **U8g2**（`olikraus/U8g2`，PlatformIO 自动下载）：原生提供 `U8G2_SSD1306_72X40_ER_F_HW_I2C`、64×32、128×32、128×64 及 SH1106 构造，适合 0.42 寸 OLED 的 72×40/64×32 分辨率。相比 Adafruit_SSD1306 需要自定义 72×40 构造/偏移，U8g2 更直接；具体若 U8g2 某分辨率构造不可用，按“方案”中的回退顺序处理并在串口说明。

### 探测固件行为设计

固件单文件 `src/main.cpp`，启动后串口输出统一前缀，方便自动验收 grep：

1. **启动与串口**：`Serial.begin(115200)`，最多等待 USB 枚举 3 秒（不无限阻塞）；打印 `=== ESP32-C3 HW PROBE ===`。
2. **芯片信息 `probeChipInfo()`**：打印 `[CHIP]`，包含 `ESP.getChipModel()`、修订、核心数、主频、flash size、free heap、SDK 版本、efuse MAC（格式化为 `XX:XX:XX:XX:XX:XX`）。
3. **I2C + OLED 探测 `probeI2cDisplay()`**：
   - 候选 I2C 引脚对按顺序尝试：`(5,6) (8,9) (4,5) (6,7) (2,3) (3,4)`，常量名 `I2C_CANDIDATES`，便于修改；每组 `Wire.begin(sda, scl)` 后扫描 `0x08–0x77`，打印 `[I2C]` 及所有应答地址，并特别标注 `0x3C/0x3D`（例如 `[I2C] found 0x3D (OLED candidate)`）；扫描后 `Wire.end()` 再试下一组。
   - 一旦某组扫描到 `0x3C` 或 `0x3D`，记录该组为屏幕 I2C 引脚，使用 **U8g2** 按以下顺序尝试初始化并显示：
     1. SSD1306 **72×40**（`U8G2_SSD1306_72X40_ER_F_HW_I2C`，0.42 寸最常见）；
     2. SSD1306 **64×32**（使用 U8g2 对应 64×32 构造，如 `U8G2_SSD1306_64X32_1F_F_HW_I2C`；若当前库版本无此构造则跳过并串口说明）；
     3. SSD1306 **128×32**（兼容回退）；
     4. SSD1306 **128×64**（兼容回退）；
     5. SH1106 **128×64**（兼容回退）。
   - 地址处理：U8g2 的 `setI2CAddress()` 需要 8 位地址，传入 `addr << 1`（`0x3C→0x78`，`0x3D→0x7A`）；构造时传入候选 SDA/SCL 引脚（U8g2 HW I2C 在 ESP32 上支持 clock/data 参数），或先用 `Wire.begin(sda, scl)`。
   - **极小屏显示内容必须极简**：字体用 5×7 或 6×10 小字体，位置按实际宽高计算，不能硬编码超过 72×40 的坐标：
     - 第一行：地址短标，例如 `0x3D OK`（字符串宽度 ≤ 72 像素）；
     - 下方：一个简单图形（如 1 像素边框的矩形框、小进度条或 8×8 像素块），不画多行文本，不写长字符串。
     - 每次尝试成功后串口打印 `[OLED] controller=SSD1306 size=72x40 addr=0x3D OK`（实际控制器/尺寸/地址按探测结果）。
   - 若所有候选引脚都无 `0x3C/0x3D`，打印 `[I2C] no 0x3C/0x3D found`，并提示可能是接线不在候选引脚或并非 I2C OLED；不初始化 SPI 屏。
   - 候选对扫描和尝试不能影响后续按钮/LED 探测；识别到的 I2C 引脚要记录，供按钮探测排除。
4. **LED 探测 `probeLeds()`**：候选常量 `LED_CANDIDATES[] = {8, 2, 10}`。对每个引脚 `pinMode(OUTPUT)`，用 `LOW 300ms → HIGH 300ms` 交替 3 次（兼容共阳/共阴两种接法），串口打印 `[LED] blinking GPIOx`；结束后引脚设为 `INPUT` 高阻。LED 探测放在 I2C/OLED 探测之后；若与已识别 I2C 引脚冲突，串口提醒用户观察时以实际闪烁为准。
5. **按钮探测 `probeButtons()`**：候选常量 `BUTTON_CANDIDATES[] = {0,1,2,3,4,5,6,7,9,10}`（避开 GPIO18/19 USB、GPIO20/21 UART0、flash 引脚）。运行时排除已被 I2C 使用的引脚并说明。全部设 `INPUT_PULLUP`；串口打印提示：“请依次按下两个按钮（每次按下后松开）”。主循环用 `millis()` 每 10–20ms 轮询，带约 50ms 消抖，检测低电平/下降沿时打印 `[BTN] GPIOx pressed`。按钮检测持续运行，不阻塞主循环。
6. **WiFi 自检 `probeWifi()`**：启动时执行一次 `WiFi.mode(WIFI_STA)`、`WiFi.disconnect()`、`WiFi.scanNetworks()`，打印 `[WIFI] scan done, aps=<N>`（可附前几个 SSID/RSSI，扫描后 `WiFi.scanDelete()`）。仅扫描，不连接、不保存凭据。
7. **主循环非阻塞**：启动流程完成后进入 `loop()`，用 `millis()` 每 5 秒打印 `[ALIVE]`，每 20 秒打印一行摘要：`[SUMMARY] chip=ESP32-C3 i2c=<地址列表|none> WiFi_aps=<N|wait>`。这样后打开的串口监视器也能在 50 秒内抓到全部验收关键字；同时持续检测按钮。可选串口单字符命令 `l`/`i`/`w` 重跑 LED/I2C/WiFi 探测（不强制）。

### 探测顺序与串口约定

- 启动串口 → 芯片信息 → I2C/OLED → LED 闪烁 → 按钮探测（持续）→ WiFi 扫描 → 主循环摘要。
- 串口关键字（自动验收依赖）：`ESP32-C3`、`[CHIP]`、`[I2C]`、`[OLED]`、`[LED]`、`[BTN]`、`[WIFI]`、`[SUMMARY]`、`i2c=`、`WiFi_aps=`、`OK`。

### 并行与依赖规划

- 并行组 A：T1（git init + `.gitignore`）、T2（工具链安装）、T3（工程与探测源码）、T6（玩法清单文档）。四者文件集合互不重叠。
- 组 B：T4（编译），依赖 T2 + T3。
- 组 C：T5（烧录 + 串口日志），依赖 T4。
- 共享文件：`platformio.ini`、`src/main.cpp` 由 T3 创建，T4/T5 只允许为编译/启动阻塞问题做最小修复；因存在依赖链，串行执行不会冲突。

## 任务卡

> 以下所有验收命令默认在项目根目录 `/home/pico/文档/默认项目` 执行；PlatformIO 使用 `$HOME/.local/bin/pio`，命令中统一 `export PATH="$HOME/.local/bin:$PATH"`。

### T1 初始化 git 仓库并添加 .gitignore

- 依赖：无
- 文件：`.gitignore`、`.git/**`
- 内容：
  - 在 `/home/pico/文档/默认项目` 执行 `git init`，使当前分支为 `main`（`git init -b main`；旧版本 git 用 `git init && git symbolic-ref HEAD refs/heads/main`）。
  - 新建 `.gitignore`，至少包含：
    ```
    .pio/
    .vscode/
    *.log
    .DS_Store
    ```
  - 不提交 commit（避免依赖本机 git user 配置），不修改其他文件。
- 验收：
  ```
  set -e
  cd /home/pico/文档/默认项目
  test -d .git
  test "$(git rev-parse --is-inside-work-tree)" = "true"
  test -f .gitignore
  grep -q '^\.pio/$' .gitignore
  echo GIT_INIT_OK
  ```
  预期退出码 0，输出 `GIT_INIT_OK`。
- 边界：不要创建/修改源码、`docs/plans/esp32c3-hw-probe.md`、`docs/esp32c3-small-screen-ideas.md`；不要执行 `git commit`；不要添加远程仓库。

### T2 安装 PlatformIO Core 与 espressif32 平台

- 依赖：无
- 文件：`~/.local/**`、`~/.platformio/**`（工具链安装产物，非项目源码；不修改项目文件）
- 内容：
  - 执行 `python3 -m pip install --user --upgrade platformio`（可用 `pip3` 备选；不要用 sudo）。
  - 确认 `pio` 位于 `$HOME/.local/bin/pio`；若该目录不在 PATH，后续命令均显式 `export PATH="$HOME/.local/bin:$PATH"`。
  - 安装 PlatformIO 的 `espressif32` 平台：`pio pkg install --global --platform espressif32`；若该子命令选项报错，改用 `pio platform install espressif32`。首次下载 platform 包可能耗时数分钟，网络失败可重试（最多 3 次）。
  - 说明：framework、RISC-V 工具链等可能还会在 T4 首次编译时继续下载，属于正常现象。
- 验收：
  ```
  set -e
  export PATH="$HOME/.local/bin:$PATH"
  command -v pio
  pio --version
  test -d "$HOME/.platformio/platforms/espressif32"
  echo PLATFORMIO_READY
  ```
  预期退出码 0，打印 PlatformIO Core 版本，输出 `PLATFORMIO_READY`。
- 边界：不要用 sudo；不要修改项目目录中的任何文件；不要安装 ESP-IDF 或 Arduino IDE；不要修改系统 Python 包。

### T3 创建 PlatformIO 工程与硬件探测固件源码

- 依赖：无（仅写文件，不要求此时已安装工具链）
- 文件：`platformio.ini`、`src/main.cpp`
- 内容：
  - `platformio.ini` 包含：
    - `[env:esp32c3]`
    - `platform = espressif32@6.9.0`
    - `board = esp32-c3-devkitm-1`
    - `framework = arduino`
    - `board_build.flash_mode = dio`
    - `build_flags = -DARDUINO_USB_MODE=1 -DARDUINO_USB_CDC_ON_BOOT=1`
    - `monitor_speed = 115200`
    - `monitor_dtr = 0`
    - `monitor_rts = 0`
    - `lib_deps`：`olikraus/U8g2`（使用 PlatformIO 注册表可解析的版本约束，如 `@^2.35.30`；仅用于 OLED 初始化与绘图）。
  - `src/main.cpp` 实现 `setup()` + `loop()`，并明确包含以下函数名（验收依赖）：`probeChipInfo()`、`probeI2cDisplay()`、`probeLeds()`、`probeButtons()`、`probeWifi()`；`setup()` 依次调用芯片、I2C/OLED、LED、按钮初始化、WiFi，`loop()` 持续轮询按钮并每 5 秒打印 `[ALIVE]`、每 20 秒打印 `[SUMMARY] chip=ESP32-C3 i2c=<...> WiFi_aps=<...>`。
  - 使用常量 `I2C_CANDIDATES`（包含 `(5,6)`、`(8,9)`、`(4,5)`、`(6,7)`、`(2,3)`、`(3,4)`）、`LED_CANDIDATES`（包含 `8, 2, 10`）、`BUTTON_CANDIDATES`（包含 `0,1,2,3,4,5,6,7,9,10`）。
  - I2C 扫描循环覆盖 `0x08` 到 `0x77`；重点识别 `0x3C` 和 `0x3D`；用 U8g2 依次尝试 SSD1306 `72X40`、`64X32`、`128X32`、`128X64` 与 SH1106 128×64 回退，并在源码中出现 `U8g2`、`U8G2_SSD1306_72X40_ER_F_HW_I2C`（或等价 72X40 构造）、`64X32`、`128X32`、`128X64`、`SH1106`、`setI2CAddress`。
  - 极小屏显示：只显示地址短标 `0x3D OK`（按实际地址生成，使用 `drawStr` 或等价绘图调用）和简单图形（矩形框/进度条/像素块），不得绘制多行文本或超大字符串；使用小字体并按屏幕宽高计算坐标。
  - 按钮使用 `INPUT_PULLUP`，带消抖并打印 `[BTN] GPIOx pressed`；WiFi 使用 `WiFi.scanNetworks()` 并打印 `[WIFI]`；LED 逐个候选闪烁并打印 `[LED] blinking GPIOx`。
  - 按“方案”章节的串口关键字与行为实现；启动时等待 USB 串口最多 3 秒；不连接 WiFi、不保存凭据。
- 验收：
  ```
  set -e
  cd /home/pico/文档/默认项目
  test -f platformio.ini && test -s src/main.cpp
  grep -q 'board = esp32-c3-devkitm-1' platformio.ini
  grep -q 'framework = arduino' platformio.ini
  grep -q 'board_build.flash_mode = dio' platformio.ini
  grep -q 'ARDUINO_USB_CDC_ON_BOOT=1' platformio.ini
  grep -q 'ARDUINO_USB_MODE=1' platformio.ini
  grep -q 'monitor_dtr = 0' platformio.ini
  grep -q 'monitor_rts = 0' platformio.ini
  grep -q 'U8g2' platformio.ini
  for fn in probeChipInfo probeI2cDisplay probeLeds probeButtons probeWifi; do
    grep -q "$fn" src/main.cpp
  done
  grep -q 'I2C_CANDIDATES' src/main.cpp
  grep -q 'LED_CANDIDATES' src/main.cpp
  grep -q 'BUTTON_CANDIDATES' src/main.cpp
  grep -q '0x08' src/main.cpp && grep -q '0x77' src/main.cpp
  grep -q '0x3C' src/main.cpp && grep -q '0x3D' src/main.cpp
  grep -q 'U8g2' src/main.cpp
  grep -q '72X40' src/main.cpp
  grep -q '64X32' src/main.cpp
  grep -q '128X32' src/main.cpp
  grep -q '128X64' src/main.cpp
  grep -q 'SH1106' src/main.cpp
  grep -q 'setI2CAddress' src/main.cpp
  grep -q 'OK' src/main.cpp
  grep -q 'INPUT_PULLUP' src/main.cpp
  grep -q 'scanNetworks' src/main.cpp
  grep -q '\[SUMMARY\]' src/main.cpp
  grep -q 'WiFi_aps=' src/main.cpp
  echo STATIC_OK
  ```
  预期退出码 0，输出 `STATIC_OK`。
- 边界：不要烧录/上传；不要安装依赖；不要创建 `src/main.cpp` 之外的新源码文件；不要实现游戏/联网 API；不要改 docs 或 `.gitignore`。

### T4 编译固件

- 依赖：T2、T3
- 文件：`platformio.ini`、`src/main.cpp`（仅允许为消除编译错误做最小修改，不得改变探测功能与串口关键字）、`.pio/**`（构建产物）
- 内容：
  - 执行 `pio run -e esp32c3`。首次编译会下载 Arduino framework、RISC-V 工具链、U8g2 库等，可能耗时 5–15 分钟；给命令足够超时（≥900 秒）或后台运行后等待完成。
  - 若编译失败，只针对报错做最小修复（例如 U8g2 构造名称/库版本约束、头文件/接口兼容、板级配置），保持 T3 的函数名、串口关键字、候选引脚清单不变；不得改为 ESP-IDF、不得升级到不相关的新依赖。
  - 记录最终编译日志中 PlatformIO 版本、平台/框架版本、RAM/Flash 占用。
- 验收：
  ```
  set -e
  export PATH="$HOME/.local/bin:$PATH"
  cd /home/pico/文档/默认项目
  pio run -e esp32c3
  test -s .pio/build/esp32c3/firmware.bin
  echo BUILD_OK
  ```
  预期退出码 0，末尾出现 `SUCCESS`，`.pio/build/esp32c3/firmware.bin` 存在且非空，输出 `BUILD_OK`。
- 边界：不要执行 upload；不要烧录；不要改玩法文档；不要做无关重构；若编译失败涉及硬件不匹配，停止并记录完整错误。

### T5 烧录并收集串口探测日志

- 依赖：T4；需要开发板连接在 `/dev/ttyACM0`（若实际端口变化，按 `ls /dev/ttyACM*` 调整命令中的端口并记录）
- 文件：`/tmp/esp32c3_probe.log`、`.pio/**`；允许为修复启动/输出/串口问题最小修改 `platformio.ini`、`src/main.cpp`（修改后必须重新编译并烧录，且在回报中说明改了什么）
- 内容：
  1. 确认端口存在：`ls -l /dev/ttyACM0`。确保没有其他 `pio device monitor` 占用端口。
  2. 烧录：`pio run -e esp32c3 -t upload --upload-port /dev/ttyACM0`。ESP32-C3 USB-JTAG/Serial 通常自动进入下载模式。若自动进入失败或超时：先确认端口未被占用，然后按住板载 BOOT 按钮（通常 GPIO9）不放，按一下 RST（EN）再松开 RST，随后松开 BOOT，再重试烧录；或按住 BOOT 重新插 USB 后重试。若报芯片型号不是 ESP32-C3，停止并报告，不要强制烧录。
  3. 捕获串口日志：`timeout 50s pio device monitor -p /dev/ttyACM0 -b 115200 > /tmp/esp32c3_probe.log 2>&1 || true`。固件每 20 秒打印 `[SUMMARY]`，50 秒内必能抓到；若日志为空，按一下 RST 后重试一次，或手动运行 monitor 观察后 Ctrl+C。
  4. 自动验收：检查日志包含芯片、I2C、WiFi 摘要关键字。
  5. **需用户物理确认（非自动验收）**：向用户提供以下观察清单并在有回答时记录：
     - I2C 扫描是否发现 `0x3C/0x3D`，0.42 寸 OLED 是否显示极简内容（如 `0x3D OK` + 简单图形；记录串口 `[OLED]` 报告的控制器/尺寸/地址，重点看 `72x40` 或 `64x32`）。
     - LED 探测期间，GPIO8/GPIO2/GPIO10 中哪个让板载灯实际亮起。
     - 依次按下两个按钮时，串口是否打印 `[BTN] GPIOx pressed`，分别对应哪个 GPIO。
     - `[WIFI]` 输出的 AP 数量是否 > 0。
  说明：自动验收通过即可完成本卡；物理观察结果单独列出，未获得用户回答时标注“待用户确认”，不阻塞自动验收。
- 验收：
  ```
  set -e
  export PATH="$HOME/.local/bin:$PATH"
  cd /home/pico/文档/默认项目
  pio run -e esp32c3 -t upload --upload-port /dev/ttyACM0
  timeout 50s pio device monitor -p /dev/ttyACM0 -b 115200 > /tmp/esp32c3_probe.log 2>&1 || true
  grep -q 'ESP32-C3' /tmp/esp32c3_probe.log
  grep -q '\[SUMMARY\]' /tmp/esp32c3_probe.log
  grep -q 'i2c=' /tmp/esp32c3_probe.log
  grep -q 'WiFi_aps=' /tmp/esp32c3_probe.log
  echo UPLOAD_AND_LOG_OK
  ```
  预期退出码 0，输出 `UPLOAD_AND_LOG_OK`；同时保存 `/tmp/esp32c3_probe.log` 供回报引用。屏幕显示、LED 实亮、按钮 GPIO 为“需用户观察，非自动验收”。
- 边界：不要实现新玩法功能；不要修改 `docs/`；若硬件无法进入下载/无法识别，停止并回报，不反复强刷；不要擦除整片 flash。

### T6 编写 0.42 寸 OLED 小屏玩法清单

- 依赖：无（可先于 T5 完成；若 T5 结果已出，可在文档末尾追加“实际探测结果”小节，但不阻塞）
- 文件：`docs/esp32c3-small-screen-ideas.md`
- 内容：
  - 文档开头简要说明硬件能力：**0.42 寸 OLED，约 72×40（部分 64×32）像素、单色、I2C、SSD1306**；ESP32-C3（单核、有限 RAM、4MB flash、无 PSRAM）；2 个按钮、1 个 LED、2.4GHz WiFi。说明小屏的定位：一屏只放 1 个核心信息或 1 行短文本/小图形，适合极简信息显示、表情脸、进度条、计时器、滚动短文本、传感器/网络状态，不适合复杂游戏画面。
  - 给出 8 个左右（严格 6–10 个）适合 72×40/64×32 极简屏的点子，每个必须使用 `### N. 点子名称` 作为三级标题，并包含一行以 `- 交互：` 开头的说明，一句话讲清两个按钮、LED、屏幕（及 WiFi，如需要）怎么配合。建议覆盖：极简时钟/番茄钟、迷你宠物脸/表情、WiFi 信号或网络状态屏、计数器/打卡器、传感器数值仪表、滚动短文本/消息牌、BLE/WiFi 遥控状态屏、极简氛围灯状态、简化反应/猜数字小游戏、电量/系统状态等。
  - 必须有 `## 不适合的方向（局限）`（或含“不适合/局限”的小节），明确说明 72×40（约 2880 像素）/64×32 的显示限制，**排除贪吃蛇、俄罗斯方块、打砖块等复杂游戏画面**以及多行天气详情/大菜单；如提“超简化版”玩法，必须标注局限并说明只能显示单数字/单图形。
  - 每个点子可补充 `- 依赖：`（如 WiFi、外接传感器/灯）和难度说明，但不要写实现代码，不夸大硬件能力。
  - 文档中出现“0.42”“72×40 或 72x40”“屏幕”“按钮”“LED”“WiFi”关键词。
- 验收：
  ```
  set -e
  cd /home/pico/文档/默认项目
  test -f docs/esp32c3-small-screen-ideas.md
  python3 - <<'PY'
  import re
  from pathlib import Path
  text = Path('docs/esp32c3-small-screen-ideas.md').read_text(encoding='utf-8')
  assert '0.42' in text, '缺少 0.42 寸说明'
  assert re.search(r'72\s*[×xX]\s*40', text), '缺少 72x40 分辨率说明'
  assert re.search(r'不适合|局限', text), '缺少局限/不适合方向说明'
  for banned in ('贪吃蛇',):
      assert banned in text, '应在局限说明中提及贪吃蛇等复杂游戏'
  items = re.findall(r'^###\s+\S+', text, re.M)
  assert 6 <= len(items) <= 10, f'期望 6-10 个点子，实际 {len(items)}'
  maps = re.findall(r'^-\s*交互[：:]', text, re.M)
  assert len(maps) >= len(items), f'每个点子都需要交互映射行，实际 {len(maps)}/{len(items)}'
  for kw in ('屏幕', '按钮', 'LED', 'WiFi'):
      assert kw in text, f'缺少关键词 {kw}'
  print(f'IDEAS_OK count={len(items)} mappings={len(maps)}')
  PY
  ```
  预期退出码 0，输出 `IDEAS_OK count=<6-10> mappings=<>=count>`。
- 边界：不要修改 `docs/plans/esp32c3-hw-probe.md`；不要修改任何源码或平台配置；不要写玩法实现代码。

## 测试策略

- **自动验收（每张卡均覆盖）**：
  - T1：git 仓库与 `.gitignore` 检查。
  - T2：`pio --version` 与平台目录存在。
  - T3：源码静态检查（配置文件关键项、探测函数名、I2C 地址范围、0x3C/0x3D、U8g2 的 72X40/64X32/128X32/128X64/SH1106 构造、setI2CAddress、极小屏显示标记、按键上拉、WiFi 扫描、摘要标记）。
  - T4：PlatformIO 编译退出码 0 且 `firmware.bin` 非空。
  - T5：烧录退出码 0，串口日志包含 `ESP32-C3`、`[SUMMARY]`、`i2c=`、`WiFi_aps=`；日志留档 `/tmp/esp32c3_probe.log`。
  - T6：文档存在、0.42/72×40 说明、局限说明、点子数量 6–10、每个点子有交互映射行、关键词齐全。
- **需用户观察（非自动验收，不阻塞任务完成）**：
  - 0.42 寸 OLED 是否实际显示 `0x3D OK`（或实际地址短标）+ 简单图形；串口 `[OLED]` 报告的控制器/尺寸/地址作为辅助证据。
  - 哪个 LED 候选（GPIO8/2/10）实际闪烁。
  - 两个按钮分别对应的 GPIO 是否出现在 `[BTN]` 日志中。
  - WiFi 扫描 AP 数是否 > 0（串口 `[WIFI]` 日志）。
- **单元/集成**：本次为硬件探测固件，不新增测试框架；通过静态检查和真实编译/烧录日志覆盖。人工确认项只用于补充硬件事实，不代替自动验收命令。

## 风险

1. **工具链下载体积与耗时**：PlatformIO Core、`espressif32` 平台、Arduino framework、RISC-V 工具链首次下载可能累计耗时 5–20 分钟或网络中断；需重试并给足命令超时。当前磁盘 115G、内存 15G 足够。
2. **自动进入下载模式失败**：esptool 可能报连接超时/无法同步。处理：确认 `/dev/ttyACM0` 未被 monitor 占用，确认端口号未在重新枚举后变成 `/dev/ttyACM1`；按住 BOOT（GPIO9）再按 RST 或重新插 USB 后重试。
3. **USB-CDC 串口无输出**：若缺少 `ARDUINO_USB_CDC_ON_BOOT=1` 会输出到 UART0；若 monitor 的 DTR/RTS 干扰会复位/卡住。通过 `platformio.ini` 的 USB CDC 标志与 `monitor_dtr=0`/`monitor_rts=0` 规避；仍无输出时按 RST 重试或使用 `pio device monitor -p /dev/ttyACM0 -b 115200`。
4. **0.42 寸 OLED 驱动/分辨率差异**：0.42 寸常见 SSD1306 72×40，也有 64×32，地址常见 `0x3D`（也有 `0x3C`）；不同批次可能有列偏移/面板差异，U8g2 的 `72X40_ER` 构造已处理常见偏移。若显示错位/花屏，按 `64X32 → 128X32 → 128X64 → SH1106` 回退并记录串口结果；若某 U8g2 构造在所用版本缺失，T4 按编译错误最小调整，不改探测目标。
5. **屏幕不是 I2C OLED 或接线不在候选引脚**：探测固件会明确打印未发现 `0x3C/0x3D`；本次不扩展 SPI 驱动，记录现象并请用户拍排线/看丝印，后续单独开任务。
6. **Flash 模式/容量不匹配导致启动循环**：使用 `esp32-c3-devkitm-1`（4MB）并设 `board_build.flash_mode = dio`；若仍异常，记录 esptool 输出并按实际 flash 调整配置，不盲目改板型。
7. **按钮探测与 I2C/BOOT 引脚冲突**：GPIO9 是 BOOT 按钮常见引脚，GPIO8 是常见板载 LED 引脚，可能与 I2C 候选重叠。固件运行时排除已识别 I2C 引脚并打印说明；用户按下按钮时以实际串口输出为准。
8. **LED 候选不全或极性不同**：GPIO8/2/10 只是 Supermini 常见候选；若均不亮，记录“未确认”，后续让用户查板子丝印，不影响其他探测。
9. **版本漂移**：固定 `espressif32@6.9.0` 和 U8g2 版本约束；若下载源缺包/不兼容，T4 只做最小配置修复并记录版本，不升级无关依赖。
10. **目录非 git 导致无法追踪改动**：由 T1 先完成 `git init` 与 `.gitignore`，确保构建产物 `.pio/` 不被版本跟踪。

## 回滚

- 代码/配置回滚：删除本次新增文件 `platformio.ini`、`src/`、`docs/esp32c3-small-screen-ideas.md`（以及构建产物 `.pio/`）即可恢复空项目；`.git/` 与 `.gitignore` 如不需要可整体移除 `.git` 目录（谨慎）。
- 烧录回滚：重新编译并烧录官方 Blink/空白 Arduino 示例覆盖当前固件；如需清空板子，可在后续使用 esptool `erase_flash`（本次不做，不纳入默认流程）。
- 工具链回滚：`python3 -m pip uninstall platformio` 并删除 `~/.platformio`（不影响系统包）；T2 未使用 sudo，系统环境无残留。
- 若中途编译或烧录失败：保留 `/tmp/esp32c3_probe.log` 与完整错误输出，撤销未验证的临时修改，回到最近一次可编译状态再报告。
