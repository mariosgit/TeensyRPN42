#!/usr/bin/env python3
"""Set the TeensyRPN42 RTC to this computer's local time over USB serial.

    python3 tools/settime.py [port]

Sends "TYYYYMMDDHHMMSS" right at the start of a second and prints the board's answer.
The port is found by USB ID like tools/dfu_upload.py (PORT env or argument overrides).
Close a running serial monitor first, or type the T command into the monitor yourself.
"""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from dfu_upload import drain, find_port, open_port  # noqa: E402


def main():
    port = sys.argv[1] if len(sys.argv) > 1 else find_port()
    if not port:
        sys.exit("TeensyRPN42 serial port not found (0483:5740); pass it as argument")
    fd = open_port(port)
    drain(fd, 0.2)
    time.sleep(1 - time.time() % 1)  # on the second
    cmd = time.strftime("T%Y%m%d%H%M%S\n", time.localtime(round(time.time())))
    os.write(fd, cmd.encode())
    print(f"{port}: sent {cmd.strip()}")
    print(drain(fd, 0.6).strip())
    os.close(fd)


if __name__ == "__main__":
    main()
