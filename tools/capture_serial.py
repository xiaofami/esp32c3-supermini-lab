#!/usr/bin/env python3
"""用 pyserial 直读串口并落盘，避开非 TTY 环境下 pio device monitor 的崩溃。

只负责采集：不做判定、不烧录。
"""

import argparse
import time

import serial


def main():
    parser = argparse.ArgumentParser(
        description="Read lines from a serial port and write them to a file."
    )
    parser.add_argument(
        "--port",
        default="/dev/ttyACM0",
        help="serial port to read (default: /dev/ttyACM0)",
    )
    parser.add_argument(
        "--baud",
        type=int,
        default=115200,
        help="baud rate (default: 115200)",
    )
    parser.add_argument(
        "--seconds",
        type=float,
        default=60,
        help="capture duration in seconds (default: 60)",
    )
    parser.add_argument(
        "--out",
        required=True,
        help="output file path (required)",
    )
    args = parser.parse_args()

    start = time.monotonic()
    lines = 0

    with serial.Serial(
        port=args.port,
        baudrate=args.baud,
        timeout=1,
        dsrdtr=False,
        rtscts=False,
    ) as ser:
        # 显式拉低 DTR/RTS，避免打开串口时复位开发板干扰采集
        ser.dtr = False
        ser.rts = False

        with open(args.out, "w", encoding="utf-8", errors="replace") as f:
            while time.monotonic() - start < args.seconds:
                raw = ser.readline()
                if not raw:
                    # 超时无数据，继续等待直到超过采集时长
                    continue
                f.write(raw.decode("utf-8", errors="replace"))
                f.flush()
                lines += 1

    print(f"CAPTURE_DONE lines={lines}")


if __name__ == "__main__":
    main()
