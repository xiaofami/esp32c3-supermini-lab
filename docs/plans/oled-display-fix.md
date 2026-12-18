# 修复 0.42 寸 OLED 在 ESP32-C3 探测固件中 `oled=none` 的问题（屏幕先点亮）

## 目标

让已连接的 0.42 寸 I2C OLED 在当前 ESP32-C3 探测固件里真正显示内容：扫描到的 `0x3C`（SDA=GPIO5、SCL=GPIO6）能被 U8g2 正确初始化，屏幕上出现极简标记（`0x3C OK` + 小图形），串口 `[SUMMARY]` 真实报告 `oled=<driver> <size> @0x3C OK`。同时消除上一轮为绕过死锁引入的后台超时任务与并发竞态，使 `oled=OK` 真实反映显示状态。

本计划是上一轮「硬件探测固件」项目（`docs/plans/esp32c3-hw-probe.md`）的延续，只收敛 OLED 显示这一件事。

## 非目标

- 不改动芯片/I2C 扫描/LED/按钮/WiFi/`[ALIVE]`/`[SUMMARY]` 等其他探测功能，全部保留。
- 不做玩法固件、不改 `docs/esp32c3-small-screen-ideas.md`、`docs/plans/esp32c3-hw-probe.md`。
- 不改 `opencode-free-call.sh`、`oc_bridge.py`、`OC_BRIDGE_USAGE.md`、`__pycache__/` 等环境/桥接文件。
- 不升级/更换依赖库（继续 U8g2 2.36.18、`espressif32@6.9.0`、Arduino framework），不引入 Adafruit_SSD1306 等新库。
- 不做 SPI 屏驱动、不配置网络、不加自动化测试框架、不改 CI。
- 不擦除整片 flash，不改板型。

## 现状与约束

**项目与环境（已实测确认，执行者直接复用，不要重新验证工具链）：**

- 目录 `/home/pico/文档/默认项目`，git 仓库（分支 main，**无 commit**、文件 untracked），**不要用 git diff 作基线判断**。
- PlatformIO Core 6.1.19 位于 `~/.local/bin/pio`，所有命令需先 `export PATH="$HOME/.local/bin:$PATH"`；平台 `espressif32@6.9.0`、framework-arduinoespressif32、U8g2 2.36.18、riscv32 工具链均齐备。
- 板子接在 `/dev/ttyACM0`（Espressif `303a:1001` USB-CDC/JTAG）。编译：`pio run -e esp32c3`；烧录：`pio run -e esp32c3 -t upload --upload-port /dev/ttyACM0`。
- **串口采集必须用 python serial 直读**：本环境非 TTY，`pio device monitor` 会因 miniterm `termios.error(25, 'Inappropriate ioctl for device')` 崩溃。上一轮已验证 pyserial 直读可行（PlatformIO 自带 pyserial，无需额外安装）。
- 芯片：ESP32-C3 rev4、单核 160MHz、4MB flash、MAC `d4:05:92:e6:dc:b8`。

**屏幕关键事实：**

- I2C 扫描找到 `0x3C`；SDA=**GPIO5**、SCL=**GPIO6**（非 ESP32-C3 常见默认引脚，这点很关键）。
- 屏为 0.42 寸 OLED，真实分辨率未知（可能 72×40 或 64×32），驱动 SSD1306 或 SH1106，I2C。

**当前失败现象：**

- 日志出现 `[I2C] found 0x3C ... SDA=GPIO5 SCL=GPIO6`，但随后 `[OLED] init timed out (I2C busy), continue without display`、`[OLED] all drivers failed`、`[SUMMARY] ... oled=none`。
- 根因线索：`U8G2_*_F_HW_I2C` 的 `disp->begin()` 卡死——日志末尾到 uptime≈46s 才出现 `[DBG] begin() returned true`/`drawing marker`，远超 4 秒超时窗口。推测 HW_I2C 构造在 ESP32 Arduino 上重新初始化 `Wire` 用默认引脚，覆盖探测阶段设定的 GPIO5/6，导致对错误引脚通信、总线挂死；也不排除分辨率/驱动不匹配或地址位移问题。

**现有代码结构（`src/main.cpp`，约 550 行）：**

- `I2C_CANDIDATES[]` 含 `{5,6}` 为首选；探测到 `0x3C` 后记录 `g_i2cSda=5`、`g_i2cScl=6`、`g_oledAddr=0x3C`，`Wire.begin(5,6)` 后进入 OLED 初始化。
- `initOledDrivers(uint8_t addr7)`：依次用 5 个 **HW_I2C** 静态构造（SSD1306 72X40 / 64X32 / 128X32 / 128X64、SH1106 128X64），构造传参 `(U8G2_R0, U8X8_PIN_NONE, g_i2cScl, g_i2cSda)` 即 `(rotation, reset, clock, data)`。
- `tryDisplay()`：`setI2CAddress(addr7 << 1)` → `begin()` → `drawMinimalMarker()`；成功写 `g_oledDesc`、`g_oledOk` 由外层设置。
- `drawMinimalMarker()`：5×7 字体画 `0x%02X OK` + 边框/进度块，坐标最大 x≈48、y≈20，适配 64×32 与 72×40，不溢出。**保留不动**。
- 上一轮绕过死锁的超时机制：`g_oledInitDone`/`g_oledInitAddr`（volatile）、`oledInitTask()`、`runOledInitWithTimeout()`（4 秒等待）；**P2 竞态**：超时后后台任务仍在跑，40s 后改写 `g_oledOk`/`g_display`（非 volatile、无 mutex），与主循环并发。

关键取舍已确定：**首选软件 I2C 构造；确认显示后同步化并删除超时任务以根治竞态**；试错最多 3 轮，不无限循环。

## 方案

### 修复路径与优先级

1. **首选（T2）**：把 `initOledDrivers()` 的 5 个构造改为 U8g2 **软件 I2C（SW_I2C）** 变体，显式传入 `clock=g_i2cScl(6)`、`data=g_i2cSda(5)`。SW_I2C 用 bit-bang（`digitalWrite`），不依赖 `Wire`，从根本上绕开「HW_I2C 构造重置 Wire 到默认引脚 → 对 GPIO5/6 通信失败 → begin 挂死」。保留 0x3C/0x3D 地址尝试与 5 种驱动回退。

   **构造参数顺序坑（必须写对）**：SW_I2C 构造签名是 `(rotation, clock, data, reset)`，与 HW_I2C 的 `(rotation, reset, clock, data)` **不同**。因此应写 `(U8G2_R0, g_i2cScl, g_i2cSda, U8X8_PIN_NONE)`，不能沿用 `(U8G2_R0, U8X8_PIN_NONE, g_i2cScl, g_i2cSda)`。

2. **备选（T4，仅在首选失败时按轮次尝试）**：
   - 轮次 1：改回 HW_I2C 构造（参数 `(U8G2_R0, U8X8_PIN_NONE, g_i2cScl, g_i2cSda)`），并在 `begin()` 前显式 `Wire.end(); Wire.begin(5,6); Wire.setClock(100000); delay(20)`，确保构造后总线引脚正确。
   - 轮次 2：在轮次 1 基础上降速到 50kHz、并把首选地址切到 0x3D（若 0x3C 能 ACK 但不出显示/花屏）。
   - 轮次 3：调整分辨率优先顺序（把 `64X32` 提到第一，或改 SH1106 优先），应对 0.42 寸真实面板不是 72×40 的情况。
   - 每轮都做「改码 → 编译 → 烧录 → 采集 → grep 判定」；任一成功即停；3 轮全失败则停止并保留全部日志回报，不进入收敛卡。

3. **诊断增强（并入 T2）**：在 `begin()` 前后加带 `millis()` 的时间戳日志，记录每个驱动构造尝试耗时，确认是否卡在某个构造；日志前缀保持 `[DBG]`/`[OLED]`，不改 `[SUMMARY]` 格式。

4. **收敛清理（T5，单独成卡）**：原因——它改的是初始化控制流，与「让屏幕显示出来」的试错解耦；若与首选修复同时改，一旦显示失败难以定位是谁的锅。确认显示成功后：删除 `oledInitTask`/`runOledInitWithTimeout`/`g_oledInitDone`/`g_oledInitAddr`，`probeI2cDisplay()` 改为同步调用 `initOledDrivers(g_oledAddr)`（失败再试 altAddr），`g_oledOk`/`g_display` 只在 setup 阶段写、loop 阶段只读，竞态自然消失。SW_I2C 下 `begin()` 是确定性的 bit-bang，不再需要超时兜底。

### 为什么不用其他做法

- 不一直用 HW_I2C：实测已卡死，且 HW_I2C 构造对 Wire 的隐式初始化是根因嫌疑。
- 不用 Adafruit_SSD1306：72×40 需自定义构造与列偏移，U8g2 原生支持 `72X40_ER`，改动更小。
- 不升依赖/换框架：需求明确不扩大技术栈；版本号固定可复现。
- 不在 T2 就清理超时机制：保持每次只改一处，便于试错定位。

### 串口约定与迭代控制

- 保留所有既有关键字：`[CHIP]` `[I2C]` `[OLED]` `[LED]` `[BTN]` `[WIFI]` `[SUMMARY]`、`i2c=`、`WiFi_aps=`。
- 成功标志：`[OLED] controller=<drv> size=<size> addr=0x3C OK` 且 `[SUMMARY] ... oled=<drv> <size> @0x3C OK`；失败标志：`init timed out` / `all drivers failed` / `oled=none`。
- 自动验收与物理确认严格分离：自动验收通过只代表字符串闭环，**不代表用户已看到屏幕显示**；后者必须明确标注「需用户物理确认」，子代理不得代替用户宣称看到内容。

## 任务卡

> 所有命令默认在 `/home/pico/文档/默认项目` 执行；每条命令前先 `export PATH="$HOME/.local/bin:$PATH"`。烧录端口固定 `/dev/ttyACM0`（若已变化，先 `ls /dev/ttyACM*` 并在回报中记录实际端口）。**同一文件 `src/main.cpp` 的修改、以及所有上板烧录，都必须串行，禁止并行抢串口。**

### T1 新增串口采集脚本（避免 pio device monitor 崩溃）

- 依赖：无
- 文件：`tools/capture_serial.py`（新建）
- 内容：
  - 用 pyserial 直读串口（`import serial`），argparse 参数：`--port`（默认 `/dev/ttyACM0`）、`--baud`（默认 `115200`）、`--seconds`（默认 `60`）、`--out`（必填）。
  - 打开串口时 `timeout=1`、`dsrdtr=False`、`rtscts=False`，打开后显式设 `dtr=False`、`rts=False`（避免复位干扰）。
  - 循环 `readline()` 直到超过 `--seconds` 秒，把每行写入 `--out` 文件并 flush；结束打印 `CAPTURE_DONE lines=<N>`。
  - 不使用 `pio device monitor`、不调用 miniterm。
- 验收：
  ```
  set -e
  cd /home/pico/文档/默认项目
  test -f tools/capture_serial.py
  python3 -c "import serial; print('PY_SERIAL', serial.VERSION)"
  python3 tools/capture_serial.py --help | grep -q -- '--seconds'
  echo CAPTURE_SCRIPT_OK
  ```
  预期退出码 0，输出 `PY_SERIAL <version>` 与 `CAPTURE_SCRIPT_OK`。
- 边界：不要烧录、不要修改 `src/main.cpp` 或 `platformio.ini`；脚本只负责采集，不做判定。

### T2 改用软件 I2C 优先方案并增强诊断（仅改码+编译，不上板）

- 依赖：无（与 T1 文件不重叠，可并行）
- 文件：`src/main.cpp`
- 内容：
  - 把 `initOledDrivers()` 中 5 个静态 U8g2 构造全部换成 **F_SW_I2C** 变体：`U8G2_SSD1306_72X40_ER_F_SW_I2C`、`U8G2_SSD1306_64X32_1F_F_SW_I2C`、`U8G2_SSD1306_128X32_UNIVISION_F_SW_I2C`、`U8G2_SSD1306_128X64_NONAME_F_SW_I2C`、`U8G2_SH1106_128X64_NONAME_F_SW_I2C`。
  - 构造参数按 `(U8G2_R0, g_i2cScl, g_i2cSda, U8X8_PIN_NONE)` 顺序传入（clock=6、data=5、reset=none）；若某构造在 U8g2 2.36.18 中不存在，查 `u8g2.h` 用等价的 SW_I2C 构造名，不改库版本、不换驱动目标。
  - 保留 `tryDisplay()` 的 `setI2CAddress(addr7 << 1)`、0x3C/0x3D 双地址尝试、5 种驱动回退顺序、`drawMinimalMarker()` 的显示内容（不要改 marker 坐标/字体）。
  - 在 `tryDisplay()` 的 `begin()` 前后各打印一条带 `millis()` 的 `[DBG]` 日志（记录 Begin 耗时）；保留 `begin() returned true/false`、`drawing marker`、`marker drawn` 日志。
  - **保留**上一轮超时任务机制（`oledInitTask`/`runOledInitWithTimeout` 等）不动，留到 T5 收敛。
- 验收：
  ```
  set -e
  export PATH="$HOME/.local/bin:$PATH"
  cd /home/pico/文档/默认项目
  pio run -e esp32c3
  grep -q 'U8G2_SSD1306_72X40_ER_F_SW_I2C' src/main.cpp
  grep -q 'U8G2_SSD1306_64X32_1F_F_SW_I2C' src/main.cpp
  grep -q 'U8G2_SH1106_128X64_NONAME_F_SW_I2C' src/main.cpp
  grep -q 'F_SW_I2C' src/main.cpp
  grep -q 'g_i2cScl, g_i2cSda, U8X8_PIN_NONE' src/main.cpp
  grep -q 'setI2CAddress' src/main.cpp
  test -s .pio/build/esp32c3/firmware.bin
  echo SW_I2C_BUILD_OK
  ```
  预期：编译 `SUCCESS`、输出 `SW_I2C_BUILD_OK`。
- 边界：不要烧录；不要改 `platformio.ini`、不要动其他探测函数；不要清理超时机制（那是 T5）。

### T3 上板验证首选方案（烧录 + 自动验收 + 物理确认）

- 依赖：T1、T2（且无其他任务占用串口）
- 文件：不修改源码；日志写入 `/tmp/oled_probe.log`
- 内容：
  1. `ls -l /dev/ttyACM0` 确认端口；确保没有其他 monitor/烧录进程占用。
  2. 烧录：`pio run -e esp32c3 -t upload --upload-port /dev/ttyACM0`。若自动进下载模式失败，按住 BOOT(GPIO9) 再点按 RST 后松开，重试一次；仍失败则停止回报，不强刷。
  3. 烧录完成后采集：`python3 tools/capture_serial.py --port /dev/ttyACM0 --seconds 60 --out /tmp/oled_probe.log`，期望输出 `CAPTURE_DONE lines=<N>`。
  4. 自动验收（见下）。日志留档。
  5. **需用户物理确认（非自动验收）**：向用户展示问题「屏幕是否真的显示了 `0x3C OK` 与小图形？显示是否清晰/无花屏？」。**子代理不得替用户回答**。未获回答时标注「待用户物理确认」，不阻塞自动验收。
- 验收（自动部分）：
  ```
  set -e
  export PATH="$HOME/.local/bin:$PATH"
  cd /home/pico/文档/默认项目
  ls -l /dev/ttyACM0
  pio run -e esp32c3 -t upload --upload-port /dev/ttyACM0
  python3 tools/capture_serial.py --port /dev/ttyACM0 --seconds 60 --out /tmp/oled_probe.log | grep -q 'CAPTURE_DONE'
  grep -q '\[I2C\] found 0x3C' /tmp/oled_probe.log
  grep -q '\[OLED\] controller=' /tmp/oled_probe.log
  grep -q 'oled=SSD1306\|oled=SH1106' /tmp/oled_probe.log
  ! grep -q 'init timed out' /tmp/oled_probe.log
  ! grep -q 'all drivers failed' /tmp/oled_probe.log
  ! grep -q 'oled=none' /tmp/oled_probe.log
  echo OLED_UPLOAD_AUTO_OK
  ```
  预期退出码 0，输出 `OLED_UPLOAD_AUTO_OK`。物理确认为独立小节，不并入此命令。
- 边界：不改源码、不改 `platformio.ini`；不要用 `pio device monitor`；若自动验收失败，保留 `/tmp/oled_probe.log` 并进入 T4，不要在 T3 内自行反复试错。

### T4 迭代修复备选方案（最多 3 轮，带明确重试规则）

- 依赖：T3 **自动验收失败**时执行（T3 成功则跳过本卡，直接 T5）
- 文件：`src/main.cpp`；日志 `/tmp/oled_iter1.log`、`/tmp/oled_iter2.log`、`/tmp/oled_iter3.log`
- 内容（严格按轮次顺序，每轮都执行「改码→编译→烧录→采集→判定」）：
  - **轮次 1 — HW_I2C + 显式 Wire.begin**：把 `initOledDrivers()` 构造改回 HW_I2C 变体（`U8G2_*_F_HW_I2C`），参数 `(U8G2_R0, U8X8_PIN_NONE, g_i2cScl, g_i2cSda)`；在 `tryDisplay()` 调用 `begin()` 前插入 `Wire.end(); Wire.begin(g_i2cSda, g_i2cScl); Wire.setClock(100000); delay(20);`。目标：确保构造后总线引脚为 5/6。
  - **轮次 2 — 降速 + 换地址**：在轮次 1 基础上把 `Wire.setClock` 改为 `50000`；并把首选地址改为 0x3D（回退 0x3C），应对地址位移/面板差异。
  - **轮次 3 — 换分辨率优先**：在轮次 1 基础上把 `64X32` 构造提到回退链第一（或改 SH1106 优先），应对真实面板非 72×40 的偏移/花屏。
  - 每轮流程命令模板（把 `<R>` 换成 1/2/3）：
    ```
    set -e
    export PATH="$HOME/.local/bin:$PATH"
    cd /home/pico/文档/默认项目
    # 按上面本轮描述修改 src/main.cpp
    pio run -e esp32c3
    pio run -e esp32c3 -t upload --upload-port /dev/ttyACM0
    python3 tools/capture_serial.py --port /dev/ttyACM0 --seconds 60 --out /tmp/oled_iter<R>.log | grep -q 'CAPTURE_DONE'
    grep -q '\[I2C\] found 0x3C' /tmp/oled_iter<R>.log
    grep -q 'oled=SSD1306\|oled=SH1106' /tmp/oled_iter<R>.log
    ! grep -q 'init timed out' /tmp/oled_iter<R>.log
    ! grep -q 'all drivers failed' /tmp/oled_iter<R>.log
    echo ITER<R>_OK
    ```
  - **判定规则**：命令退出码 0（含 `ITER<R>_OK`）＝本轮成功，立即停止后续轮次，记录成功配置（轮次号、构造、地址、时钟、分辨率顺序）到回报，进入 T5。命令非 0＝本轮失败，进入下一轮；3 轮全失败则**停止**，保留 3 份日志，回报编排者说明「屏幕未点亮」，**不进入 T5/T6**。
  - 每轮成功后仍需用户在 T6 做物理确认；本卡只保证自动验收闭环。
  - **硬性上限 3 轮**，禁止无限重试；不得为试错改 `platformio.ini` 或其他探测函数。
- 验收（卡完成时的汇总检查）：
  ```
  set -e
  cd /home/pico/文档/默认项目
  test -s /tmp/oled_iter1.log
  if grep -lq 'oled=SSD1306\|oled=SH1106' /tmp/oled_iter*.log 2>/dev/null; then
    echo ITER_SUCCESS
  else
    test -s /tmp/oled_iter2.log && test -s /tmp/oled_iter3.log && echo ITER_EXHAUSTED_REPORT
  fi
  ```
  预期：输出 `ITER_SUCCESS`（某轮成功）或 `ITER_EXHAUSTED_REPORT`（3 轮耗尽，停止回报）。
- 边界：不要跳过轮次顺序；不要改 marker 内容/其他探测功能；不要并发烧录；全失败时不要强行进入收敛卡。

### T5 收敛：同步化 OLED 初始化，删除超时任务与竞态

- 依赖：T3 成功，**或** T4 成功（`ITER_SUCCESS`）
- 文件：`src/main.cpp`
- 内容：
  - 删除全局变量 `g_oledInitDone`、`g_oledInitAddr`，删除函数 `oledInitTask()`、`runOledInitWithTimeout()`。
  - `probeI2cDisplay()` 改为同步调用：`initOledDrivers(g_oledAddr)`；若失败且备用地址在总线上应答，再同步调用 `initOledDrivers(altAddr)`；根据返回值设置 `g_oledOk`。
  - 确保 `g_oledOk`/`g_display`/`g_oledDesc` 只在 `setup()`（I2C 探测阶段）写，`loop()` 里只读取用于 `drawMinimalMarker()`；不再有后台任务并发写。
  - 保留选定的成功配置（构造、地址、时钟、分辨率顺序不变），保留 `drawMinimalMarker()` 与其他所有探测函数；保留 `[SUMMARY]` 格式。
  - 若实测发现同步调用仍可能卡在某个回退驱动的 `begin()`，允许改为「保留超时但用 `volatile` + 临界区/`std::atomic` 保护共享标志」的替代方案，并在回报中说明；默认采用同步无任务方案。
- 验收（默认同步方案）：
  ```
  set -e
  export PATH="$HOME/.local/bin:$PATH"
  cd /home/pico/文档/默认项目
  pio run -e esp32c3
  ! grep -q 'runOledInitWithTimeout' src/main.cpp
  ! grep -q 'oledInitTask' src/main.cpp
  ! grep -q 'g_oledInitDone' src/main.cpp
  ! grep -q 'g_oledInitAddr' src/main.cpp
  grep -q 'initOledDrivers' src/main.cpp
  grep -q '\[SUMMARY\]' src/main.cpp
  test -s .pio/build/esp32c3/firmware.bin
  echo OLED_SYNC_OK
  ```
  预期：编译 `SUCCESS`、输出 `OLED_SYNC_OK`。采用替代同步方案时，上述 4 条 `! grep` 改为检查存在 `volatile`/`atomic` 与临界区，并在回报中解释。
- 边界：不要改显示内容/成功配置/其他探测功能；不要上板烧录（留给 T6）；不要改 `platformio.ini`。

### T6 最终回归：烧录清理后的固件并复核显示

- 依赖：T5
- 文件：不修改源码；日志 `/tmp/oled_final.log`
- 内容：
  1. 确认端口空闲，烧录 T5 产出的固件：`pio run -e esp32c3 -t upload --upload-port /dev/ttyACM0`。
  2. 采集：`python3 tools/capture_serial.py --port /dev/ttyACM0 --seconds 60 --out /tmp/oled_final.log`，期望 `CAPTURE_DONE`。
  3. 自动验收（见下），确认清理未破坏显示与既有探测。
  4. **需用户物理确认（非自动验收）**：请用户再次目视屏幕，确认 `0x3C OK` 与小图形正常显示；记录用户对 T3/T4 阶段物理确认的回答。子代理不得代替用户宣称看到显示。
- 验收（自动部分）：
  ```
  set -e
  export PATH="$HOME/.local/bin:$PATH"
  cd /home/pico/文档/默认项目
  pio run -e esp32c3 -t upload --upload-port /dev/ttyACM0
  python3 tools/capture_serial.py --port /dev/ttyACM0 --seconds 60 --out /tmp/oled_final.log | grep -q 'CAPTURE_DONE'
  grep -q 'ESP32-C3' /tmp/oled_final.log
  grep -q '\[I2C\] found 0x3C' /tmp/oled_final.log
  grep -q '\[OLED\] controller=' /tmp/oled_final.log
  grep -q '\[SUMMARY\]' /tmp/oled_final.log
  grep -q 'oled=SSD1306\|oled=SH1106' /tmp/oled_final.log
  grep -q 'WiFi_aps=' /tmp/oled_final.log
  ! grep -q 'init timed out' /tmp/oled_final.log
  ! grep -q 'oled=none' /tmp/oled_final.log
  echo OLED_FINAL_AUTO_OK
  ```
  预期退出码 0，输出 `OLED_FINAL_AUTO_OK`。物理确认单独标注，不并入命令。
- 边界：不改源码/配置；不用 `pio device monitor`；若自动验收失败，保留日志回报，不自行反复重刷。

## 测试策略

- **单元测试**：本需求为硬件固件，不新增测试框架。T1 脚本以 `--help`/import 自检代替；T2/T5 以编译 + 静态 grep（构造名、参数顺序、超时机制是否移除）作为「单元级」检查，且都在改码后即时执行，有真实检查对象。
- **集成/自动验收**：T3/T4/T6 通过「真实烧录 + pyserial 直读日志 + grep 关键字」闭环。检查项包括：`[I2C] found 0x3C`、`[OLED] controller=... OK`、`[SUMMARY] ... oled=<drv> ... OK`（g_oledDesc 与屏幕标记地址一致＝固件字符串闭环）、无 `init timed out`/`all drivers failed`/`oled=none`，以及 WiFi/CHIP 等关键探测仍在。日志分别留档 `/tmp/oled_probe.log`、`/tmp/oled_iter*.log`、`/tmp/oled_final.log`。
- **手工/物理验证（不可被子代理替代）**：用户亲眼确认 0.42 寸屏真的显示 `0x3C OK` + 小图形、清晰无花屏。T3/T6 都明确列出该项并标注「需用户物理确认」。自动验收通过只代表字符串闭环，**不等于屏幕已点亮**。
- **迭代控制**：T4 最多 3 轮，有明确成功/失败判定与终止规则；全失败即停止回报，不无限循环。

## 风险

1. **SW_I2C 构造名/可用性**：U8g2 2.36.18 中 `72X40_ER_F_SW_I2C` 等构造名需与头文件一致；若某构造不存在，按 T2 边界查 `u8g2.h` 用等价构造，不升库。
2. **构造参数顺序传错**：SW_I2C 为 `(rotation, clock, data, reset)`，与 HW_I2C 不同；传反会导致依旧不显示。T2 验收已用 `grep 'g_i2cScl, g_i2cSda, U8X8_PIN_NONE'` 约束。
3. **真实面板分辨率/驱动未知**：72×40 vs 64×32、SSD1306 vs SH1106、列偏移都可能导致花屏/偏移。由 T4 轮次 3 调整优先顺序兜底；物理确认才能定性。
4. **HW_I2C 兜底仍卡死**：T4 轮次 1 若 begin 仍挂死，需在轮次内缩短单次等待并继续；3 轮上限防止无限挂起。
5. **竞态清理判断**：若同步化后某回退驱动仍卡死，需在 T5 改用带同步的超时方案，增加复杂度；已写明替代路径与验收调整。
6. **串口采集前置条件**：pyserial 直读需串口未被占用、烧录后端口正确重新枚举；采集脚本显式 `dtr/rts=False`，且只在烧录完成后运行。若 `/dev/ttyACM0` 变化，先 `ls /dev/ttyACM*` 并记录。
7. **物理确认缺失风险**：自动验收可能「字符串闭环但屏幕实际不亮」（如屏幕硬件/排线问题）。必须靠用户目视确认，子代理不得越权宣称显示成功。
8. **并发抢串口**：`src/main.cpp` 修改与烧录必须串行；T2 与 T1 可并行（文件不重叠），其余卡串行。

## 回滚

- 代码：因无 commit，回滚以「还原到本计划开始前 `src/main.cpp` 状态」为准（保留 T3/T4 成功配置的备份副本即可回退到「能显示但带超时任务」的版本）。`tools/capture_serial.py` 为本次新增，不需要可单独删除。
- 配置：`platformio.ini` 本计划默认不改；若 T4 曾临时改动，按记录还原。
- 固件：若清理后显示异常，重新烧录 T3/T4 成功时的固件二进制（若未保留则按成功配置重新编译烧录）。
- 日志：所有 `/tmp/oled_*.log` 保留供回报与复盘；失败时不要删除。
- 极端情况：若多次确认屏幕硬件无显示，回报编排者「软件侧已闭环，疑似屏幕硬件/接线问题」，不擅自擦 flash 或更换驱动方向之外的操作。
