"""A tiny TCP client for testing the Pico's TCP server.

    python tools/pico_client.py                     # connect to PicoW:4242, type lines, empty line quits
    python tools/pico_client.py 192.168.0.196       # by IP address
    python tools/pico_client.py PicoW hello bye     # send each word as a line, print replies, quit

Every line sent gets one line back from the Pico.
"""
import socket
import sys
import time

HOST = sys.argv[1] if len(sys.argv) > 1 else "PicoW"
PORT = 4242
lines = sys.argv[2:]

t0 = time.perf_counter()
with socket.create_connection((HOST, PORT), timeout=5.0) as conn:
    print(f"connected to {conn.getpeername()[0]}:{PORT} in {(time.perf_counter() - t0) * 1000:.1f} ms "
          f"(includes the name lookup)")
    reader = conn.makefile("r", encoding="utf-8", errors="replace", newline="\n")

    def exchange(text):
        t = time.perf_counter()
        conn.sendall((text + "\n").encode())
        reply = reader.readline()
        if not reply:
            print("the Pico closed the connection")
            return False
        print(f"{reply.rstrip()}   ({(time.perf_counter() - t) * 1000:.1f} ms)")
        return True

    if lines:
        for text in lines:
            if not exchange(text):
                break
    else:
        while True:
            text = input("> ")
            if not text or not exchange(text):
                break
