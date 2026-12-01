"""Print the RRC's debug output (USART1 on the board's UART1 port) to this window.

    python My_Projects/tools/monitor.py            # COM5, 115200, until Ctrl+C
    python My_Projects/tools/monitor.py COM5 10    # stop after 10 seconds

DTR and RTS stay OFF: on this board those two lines drive RESET and BOOT0
(the auto-ISP circuit), so leaving them on could hold the chip in reset.
"""
import sys
import time

import serial

port = sys.argv[1] if len(sys.argv) > 1 else "COM10"
seconds = float(sys.argv[2]) if len(sys.argv) > 2 else None

s = serial.Serial()
s.port, s.baudrate, s.timeout = port, 115200, 0.2
s.dtr = True          # set BEFORE open() so the lines never twitch
s.rts = False
s.open()
print(f"--- listening on {port} @115200 (Ctrl+C to stop) ---")
start = time.time()
try:
    while seconds is None or time.time() - start < seconds:
        data = s.read(256)
        if data:
            sys.stdout.write(data.decode(errors="replace"))
            sys.stdout.flush()
except KeyboardInterrupt:
    pass
finally:
    s.close()
