"""Send new firmware to the Pico over WiFi.

    python tools/ota_send.py [pico address] [firmware .bin]

Defaults: address PicoW, firmware build/demo_pico2w.bin.
The key comes from config/wifi_credentials.h (OTA_KEY), the same file the firmware is built with.
"""
import re
import socket
import sys
import time
import zlib
from pathlib import Path

PORT = 4243
PROJECT = Path(__file__).parent.parent     # this file is in <project>/tools

host = sys.argv[1] if len(sys.argv) > 1 else "PicoW"
image = Path(sys.argv[2]) if len(sys.argv) > 2 else PROJECT / "build" / "demo_pico2w.bin"

match = re.search(r'#define\s+OTA_KEY\s+"([^"]+)"', (PROJECT / "config" / "wifi_credentials.h").read_text())
if not match:
    sys.exit("no OTA_KEY in wifi_credentials.h")
key = match.group(1)

data = image.read_bytes()
crc = zlib.crc32(data)
print(f"{image.name}: {len(data)} bytes, CRC-32 {crc:08x}")

sock = socket.create_connection((host, PORT), timeout=10)
replies = sock.makefile("rb")
sock.sendall(f"OTA {len(data)} {crc:08x} {key}\n".encode())

answer = replies.readline().decode().strip()
print("pico:", answer)
if answer != "ready":
    sys.exit(1)

t0 = time.time()
step = 4096
for i in range(0, len(data), step):
    sock.sendall(data[i:i + step])       # waits whenever the Pico's receive window is full
    done = min(i + step, len(data))
    print(f"\rsent {done * 100 // len(data):3d}%  ({done} bytes, {time.time() - t0:.1f} s)", end="")
print()

sock.settimeout(60)                      # the Pico answers once the last sector is checked
for line in replies:
    print("pico:", line.decode().strip())
sock.close()
