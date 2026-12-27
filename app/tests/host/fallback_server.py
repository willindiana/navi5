# Navi5 — loopback stand-in for Navidrome's stream endpoint.
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Originals have a length and ranges. A fresh conversion is chunked, refuses ranges
# with a plain 200 and starts at timeOffset; a cached one is served like a file.
import http.server
from pathlib import Path
import subprocess
import sys
import threading
from urllib.parse import parse_qs, urlsplit

root = Path(sys.argv[1])
requests, counts, lock = [], {}, threading.Lock()


def converted(offset):
    return subprocess.run(['ffmpeg', '-v', 'error', '-ss', str(offset), '-i', str(root / 'song.tta'),
                           '-c:a', 'flac', '-f', 'flac', '-'], check=True, capture_output=True).stdout


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def log_message(self, *_):
        pass

    def file(self, data, duration):
        start, wanted = 0, self.headers.get('Range')
        if wanted:
            start = int(wanted.removeprefix('bytes=').split('-')[0])
        self.send_response(206 if wanted else 200)
        if wanted:
            self.send_header('Content-Range', f'bytes {start}-{len(data) - 1}/{len(data)}')
        self.send_header('Content-Type', 'audio/flac')
        self.send_header('X-Content-Duration', str(duration))
        self.send_header('Content-Length', str(len(data) - start))
        self.end_headers()
        self.wfile.write(data[start:])

    def fresh(self, duration):
        self.send_response(200)
        self.send_header('Content-Type', 'audio/flac')
        self.send_header('Accept-Ranges', 'none')
        if duration:
            self.send_header('X-Content-Duration', str(duration))
        self.send_header('Transfer-Encoding', 'chunked')
        self.end_headers()

    def chunks(self, data, finish=True):
        for at in range(0, len(data), 32768):
            part = data[at:at + 32768]
            self.wfile.write(b'%x\r\n' % len(part) + part + b'\r\n')
        if finish:
            self.wfile.write(b'0\r\n\r\n')
        else:
            self.wfile.flush()
            self.close_connection = True
            self.connection.shutdown(2)

    def answer(self, status, kind='text/plain', body=b'x'):
        self.send_response(status)
        self.send_header('Content-Type', kind)
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        url = urlsplit(self.path)
        if url.path == '/requests': # What was asked since the last look.
            with lock:
                body = ' '.join(requests).encode()
                requests.clear()
            self.answer(200, body=body)
            return
        query = parse_qs(url.query)
        song, form = query['id'][0], query['format'][0]
        offset = int(query.get('timeOffset', ['0'])[0])
        ranged = self.headers.get('Range') is not None
        with lock:
            requests.append(f'{song}:{form}' + (f'@{offset}' if offset else '') + ('+range' if ranged else ''))
            nth = counts[song, form] = counts.get((song, form), 0) + (not ranged)
        try:
            if form == 'raw':
                if song == 'next':
                    self.file((root / 'next.flac').read_bytes(), 0.6)
                elif song == 'song':
                    self.file((root / 'song.flac').read_bytes(), 6.17)
                elif song == 'guess':
                    self.file((root / 'guess.aac').read_bytes(), 20.02)
                elif song == 'offline':
                    self.close_connection = True
                    self.connection.shutdown(2)
                else:
                    self.file((root / 'song.tta').read_bytes(), 6.17)
                return
            assert form == 'flac'
            if song in ('empty', 'none-empty'):
                self.fresh(6.17)
                self.chunks(b'')
            elif song == 'broken':
                self.answer(500)
            elif song == 'message':
                self.answer(200, 'application/json', b'{"subsonic-response":{"status":"failed","error":{"code":0,"message":"x"}}}')
            elif song == 'denied':
                self.answer(403)
            elif song == 'busy':
                self.answer(503)
            elif song == 'hangup':
                self.close_connection = True
                self.connection.shutdown(2)
            elif song.startswith('cached'):
                assert not offset
                self.file(converted(0), 6.17)
            elif song.startswith('drop'):
                data = converted(offset)
                self.fresh(6.17)
                # Twice, at different places; the third answer is whole.
                self.chunks(data[:len(data) // 3] if nth <= 2 else data, finish=nth > 2)
            elif song.startswith('deaf'): # Drops, then the server is gone.
                if nth == 1:
                    data = converted(offset)
                    self.fresh(6.17)
                    self.chunks(data[:len(data) // 3], finish=False)
                else:
                    self.close_connection = True
                    self.connection.shutdown(2)
            elif song.startswith('cut'): # Ends as if complete.
                data = converted(offset)
                self.fresh(6.17)
                self.chunks(data[:len(data) // 3] if nth == 1 else data)
            elif song.startswith('short'): # The tag promises more than there is.
                self.fresh(12.5)
                self.chunks(converted(offset) if offset < 7 else b'')
            elif song.startswith('unknown'): # Not Navidrome: no duration, and ffmpeg leaves it out when it writes to a pipe.
                self.fresh(0)
                self.chunks(converted(offset))
            else:
                self.fresh(6.17)
                self.chunks(converted(offset))
        except OSError:
            pass # The player stopped reading.


class Server(http.server.ThreadingHTTPServer):
    def handle_error(self, request, client_address):
        if not isinstance(sys.exc_info()[1], OSError): # A closed connection is normal here.
            super().handle_error(request, client_address)


server = Server(('127.0.0.1', 0), Handler)
threading.Thread(target=server.serve_forever, daemon=True).start()
try:
    subprocess.run([str(root / 'fallback-test'), f'http://127.0.0.1:{server.server_port}'], check=True, timeout=180)
finally:
    server.shutdown()
    server.server_close()
