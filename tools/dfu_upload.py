#!/usr/bin/env python3
"""Flash over USB DFU without the BOOT0 button ('pio run -e bringup -t upload' calls this).

  dfu_upload.py <dfu-util> <firmware.bin> [port]

If no DFU device (0483:df11) is there, sends 'B' to the board's USB serial
(port arg = platformio.ini upload_port, else PORT env, else the usbmodem port of
USB device 0483:5740): the firmware restarts into
the ST ROM bootloader. Then dfu-util flashes and ':leave' starts the new firmware.
Stop 'pio device monitor' first, it holds the port.
Fallback when the firmware hangs: hold BOOT0, press reset, run the upload again.
"""
import glob
import os
import plistlib
import subprocess
import sys
import termios
import time

DFU_ID = "0483:df11"


CDC_VID, CDC_PID = 0x0483, 0x5740  # STM32duino USB CDC
PRODUCT = "MegaRPN42"              # USB product string (platformio.ini USB_PRODUCT_STRING)


def find_port():
    """The board's own USB serial, found by USB ID: never guess (other usbmodem
    devices, e.g. a Teensy, must not get the 'B'). PORT env overrides."""
    if os.environ.get("PORT"):
        return os.environ["PORT"]
    serials = []
    try:
        out = subprocess.run(["ioreg", "-r", "-c", "IOUSBHostDevice", "-a", "-l"],
                             capture_output=True).stdout
        def walk(nodes):
            for n in nodes or []:
                if n.get("idVendor") == CDC_VID and n.get("idProduct") == CDC_PID:
                    serials.append(n.get("USB Serial Number", ""))
                walk(n.get("IORegistryEntryChildren"))
        walk(plistlib.loads(out) if out else [])
    except (OSError, plistlib.InvalidFileException):
        pass
    for sn in serials:
        ports = sorted(glob.glob(f"/dev/cu.usbmodem{sn}*"))
        if ports:
            return ports[0]
    # Linux: ttyACM* whose USB device has our VID:PID (the number changes on replug
    # while another program still holds the old one); prefer our product name
    found = []
    for tty in sorted(glob.glob("/sys/class/tty/ttyACM*")):
        usb = os.path.dirname(os.path.realpath(os.path.join(tty, "device")))  # interface -> device
        def attr(name):
            try:
                with open(os.path.join(usb, name)) as f:
                    return f.read().strip()
            except OSError:
                return ""
        if attr("idVendor") == f"{CDC_VID:04x}" and attr("idProduct") == f"{CDC_PID:04x}":
            found.append((attr("product") != PRODUCT, "/dev/" + os.path.basename(tty)))
    ours = [port for other, port in found if not other]
    if ours:
        return ours[0]
    # old firmware without the name: only if it is the only 0483:5740 device
    return found[0][1] if len(found) == 1 else None


def open_port(path):
    fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    a = termios.tcgetattr(fd)
    a[0] = 0                                                  # iflag: raw
    a[1] = 0                                                  # oflag
    a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL       # cflag
    a[3] = 0                                                  # lflag: no echo, no canon
    a[4] = a[5] = termios.B115200
    termios.tcsetattr(fd, termios.TCSANOW, a)
    return fd


def drain(fd, seconds):
    out = b""
    end = time.time() + seconds
    while time.time() < end:
        try:
            chunk = os.read(fd, 4096)
            if chunk:
                out += chunk
                continue
        except BlockingIOError:
            pass
        except OSError:
            break  # device gone (it is rebooting)
        time.sleep(0.02)
    return out.decode(errors="replace")


def dfu_present(dfu_util):
    out = subprocess.run([dfu_util, "-l"], capture_output=True, text=True).stdout
    return DFU_ID in out


def ask_dfu(attempt):
    port = find_port()
    if not port:
        print("  board's USB serial (0483:5740) not found; set PORT=/dev/ttyACM... or /dev/cu.usbmodem...")
        return
    print(f"asking the board on {port} to restart into DFU" + (" (again)" if attempt else ""))
    try:
        fd = open_port(port)
        drain(fd, 0.1)
        os.write(fd, b"B")
        reply = drain(fd, 0.5)
        try:
            os.close(fd)
        except OSError:
            pass
        if "DFU" not in reply:
            tail = reply.strip().splitlines()[-1:] or ["(nothing)"]
            print(f"  no answer (firmware without 'B'?), last line: {tail[0][:80]}")
    except OSError as e:
        print(f"  port: {e}")


def wait_dfu(dfu_util, seconds):
    end = time.time() + seconds  # the ROM bootloader enumerates within ~1-2 s
    while time.time() < end:
        time.sleep(0.2)
        if dfu_present(dfu_util):
            return True
    return False


def main():
    if len(sys.argv) not in (3, 4):
        print(__doc__)
        sys.exit(2)
    dfu_util, firmware = sys.argv[1], sys.argv[2]
    if len(sys.argv) == 4 and sys.argv[3]:
        os.environ["PORT"] = sys.argv[3]

    if dfu_present(dfu_util) and find_port():
        # our board is running (its serial port is there), so this DFU device is another
        # board sitting in the ST bootloader (same 0483:df11, e.g. mbAMP2cube): don't flash it
        print("another board is in DFU mode (0483:df11) while this one runs: unplug or reset it first")
        sys.exit(1)
    if not dfu_present(dfu_util):
        for attempt in range(2):
            ask_dfu(attempt)
            if wait_dfu(dfu_util, 5.0 if attempt == 0 else 10.0):
                break
        else:
            print("no DFU device: hold BOOT0, press reset, then upload again")
            sys.exit(1)

    sys.exit(subprocess.run([dfu_util, "-d", DFU_ID, "-a", "0", "-s", "0x08000000:leave",
                             "-D", firmware]).returncode)


if __name__ == "__main__":
    main()
