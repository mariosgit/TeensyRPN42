#!/usr/bin/env python3
"""Load / save TeensyRPN42 programs over USB serial (HP-42S raw format, as Free42 Import/Export).

    python3 tools/rpn42_prog.py get [file.raw] [port]   all programs from the calculator -> file
    python3 tools/rpn42_prog.py put  file.raw  [port]   file -> calculator (added after the existing ones)

.raw files from Free42 (desktop / phone "Export Programs") and other HP-42S raw files work both ways.
get without a file name writes rpn42_YYYYMMDD-HHMMSS.raw. The port is found by USB ID like
tools/dfu_upload.py (PORT env or argument overrides). Close a running serial monitor first.

Protocol (terminal commands, see src/rpn42/rpn42_state.cpp):
    P            -> "program i: name, n bytes" lines, "RAW BEGIN <len> <crc32>", hex lines, "RAW END"
    I<hex>.      -> "RAW IMPORT <len> <crc32>", then the state is saved to flash
    errors       -> "RAW ERROR ..."
"""
import os
import sys
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from dfu_upload import drain, find_port, open_port  # noqa: E402


def read_until(fd, stops, timeout):
    """Read lines until one starts with a word in stops; returns all lines."""
    buf, lines = b"", []
    end = time.time() + timeout
    while time.time() < end:
        try:
            chunk = os.read(fd, 4096)
        except BlockingIOError:
            chunk = b""
        if not chunk:
            time.sleep(0.01)
            continue
        buf += chunk
        end = time.time() + timeout  # data keeps coming
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            line = line.decode(errors="replace").strip()
            lines.append(line)
            if any(line.startswith(s) for s in stops):
                return lines
    sys.exit("no answer from the calculator (timeout)\n" + "\n".join(lines))


def get(fd, path):
    os.write(fd, b"P")
    lines = read_until(fd, ("RAW END", "RAW ERROR"), 3)
    if lines[-1].startswith("RAW ERROR"):
        sys.exit(lines[-1])
    begin = next(i for i, l in enumerate(lines) if l.startswith("RAW BEGIN"))
    for l in lines[:begin]:
        if l.startswith("program "):
            print(l)
    _, _, n, crc = lines[begin].split()
    data = bytes.fromhex("".join(lines[begin + 1:-1]))
    if len(data) != int(n) or zlib.crc32(data) != int(crc, 16):
        sys.exit(f"transfer damaged: got {len(data)} of {n} bytes, crc mismatch")
    path = path or time.strftime("rpn42_%Y%m%d-%H%M%S.raw")
    with open(path, "wb") as f:
        f.write(data)
    print(f"saved {len(data)} bytes -> {path}")


def put(fd, path):
    data = open(path, "rb").read()
    if not data:
        sys.exit(f"{path} is empty")
    msg = b"I" + data.hex().encode() + b"."
    for i in range(0, len(msg), 512):
        os.write(fd, msg[i:i + 512])
        time.sleep(0.005)
    lines = read_until(fd, ("RAW IMPORT", "RAW ERROR"), 4)
    if lines[-1].startswith("RAW ERROR"):
        sys.exit(lines[-1])
    _, _, n, crc = lines[-1].split()
    if int(n) != len(data) or int(crc, 16) != zlib.crc32(data):
        sys.exit(f"calculator got {n} bytes / crc {crc}, sent {len(data)} / {zlib.crc32(data):08x}")
    print(f"sent {len(data)} bytes from {path}")
    print(drain(fd, 2.5).strip())  # "state (import): ... written"


def main():
    if len(sys.argv) < 2 or sys.argv[1] not in ("get", "put") or (sys.argv[1] == "put" and len(sys.argv) < 3):
        sys.exit(__doc__)
    cmd, file = sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else None
    port = sys.argv[3] if len(sys.argv) > 3 else os.environ.get("PORT") or find_port()
    if not port:
        sys.exit("TeensyRPN42 serial port not found (0483:5740); pass it as argument")
    fd = open_port(port)
    drain(fd, 0.2)
    try:
        get(fd, file) if cmd == "get" else put(fd, file)
    finally:
        os.close(fd)


if __name__ == "__main__":
    main()
