# Navi5 — loopback files with ranges, as a server sends originals.
# SPDX-License-Identifier: GPL-3.0-or-later
import http.server
from pathlib import Path
import subprocess
import sys
import threading

root, program = Path(sys.argv[1]), sys.argv[2]


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def do_GET(self):
        path = root / self.path[1:]
        if not path.is_file():
            self.send_error(404)
            return
        data, start, wanted = path.read_bytes(), 0, self.headers.get('Range')
        if wanted:
            start = int(wanted.removeprefix('bytes=').split('-')[0])
        self.send_response(206 if wanted else 200)
        if wanted:
            self.send_header('Content-Range', f'bytes {start}-{len(data) - 1}/{len(data)}')
        self.send_header('Content-Length', str(len(data) - start))
        self.end_headers()
        try:
            self.wfile.write(data[start:])
        except OSError:
            pass  # The player stopped reading.


server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
threading.Thread(target=server.serve_forever, daemon=True).start()
try:
    subprocess.run([str(root / program), f'http://127.0.0.1:{server.server_port}'], check=True, timeout=180)
finally:
    server.shutdown()
    server.server_close()
