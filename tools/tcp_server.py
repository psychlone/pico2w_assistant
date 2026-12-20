"""A tiny TCP server for testing the Pico's TCP client.

    python tools/tcp_server.py          # listen on port 5000
    python tools/tcp_server.py 6000     # another port

For every connection: read one line, print it, send one line back, close.
"""
import socket
import sys
import time

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 5000

with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as srv:
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("0.0.0.0", PORT))       # 0.0.0.0 = accept on every network adapter
    srv.listen()
    srv.settimeout(1.0)               # wake up every second so Ctrl+C works on Windows
    print(f"listening on port {PORT} (Ctrl+C to stop)", flush=True)

    try:
        while True:
            try:
                conn, (ip, port) = srv.accept()
            except socket.timeout:
                continue
            with conn:
                conn.settimeout(5.0)
                data = b""
                try:
                    while not data.endswith(b"\n"):
                        chunk = conn.recv(256)
                        if not chunk:         # the other side closed
                            break
                        data += chunk
                except socket.timeout:
                    pass
                text = data.decode(errors="replace").strip()
                print(f"{time.strftime('%H:%M:%S')}  from {ip}:{port}  '{text}' ({len(data)} bytes)",
                      flush=True)
                conn.sendall(f"PC got '{text}' at {time.strftime('%H:%M:%S')}\n".encode())
    except KeyboardInterrupt:
        pass
