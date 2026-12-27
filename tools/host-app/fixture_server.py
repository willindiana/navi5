# Navi5 host app — a small made-up Subsonic library on loopback.
# SPDX-License-Identifier: GPL-3.0-or-later
"""Answers the calls the app makes, with invented artists, drawn covers and quiet
tones. Scenarios change how it behaves; see SCENARIOS and README.md."""
import colorsys
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import threading
import time
from urllib.parse import parse_qs, urlsplit
import zlib

USER, PASSWORD = "demo", "demo"
SCENARIOS = {
    "library": "signed in, 60 albums by 12 artists",
    "login": "no saved login (server and account are printed)",
    "long": "signed in, very long, CJK, Thai, Arabic and emoji names",
    "empty": "signed in, a server with no music",
    "slow": "signed in, every answer takes 3 s",
    "errors": "signed in, library pages fail with HTTP 500",
    "offline": "a saved login whose server does not answer",
}
ARTISTS = ["Harbour Lights", "Mira Voss", "The Paper Kites Club", "Nordlys", "Ada & the Engines", "Slow Tide",
           "Juniper Falls", "Copper Wire", "Øystein Berg", "Velvet Static", "Cassette Summer", "Low Orbit"]
ALBUMS = ["Night Ferry", "Paper Lanterns", "Glass Harbour", "Seventeen Rooms", "Øde Kyst"]
TRACKS = ["Departure", "Salt Air", "Half Awake", "Signal Fires", "Undertow", "Quiet Machines", "Last Train", "Home Again"]
LONG = ["An Unreasonably Long Name That Keeps Going Well Past the Edge of Any Card, Row or Title Area, Remastered Deluxe Edition",
        "東京の夜と静かな海の向こうに見える長い長い夢の物語", "밤하늘의 별을 세다가 잠이 든 어느 겨울날의 이야기",
        "在漫长的冬夜里慢慢行驶的末班列车与远方的灯火", "เพลงยาวมากที่ไม่ยอมจบลงง่ายๆ ในคืนฝนตก",
        "أغنية طويلة جدا عن البحر والليل والمدينة القديمة", "Donaudampfschifffahrtselektrizitätenhauptbetriebswerk",
        "Emoji 🎧 & Symbols ♫ — “Quotes” / Slashes"]


class Library:
    def __init__(self, scenario):
        names, titles, tracks = (LONG, LONG[:5], LONG) if scenario == "long" else (ARTISTS, ALBUMS, TRACKS)
        self.artists, self.albums, self.songs = [], [], {}
        if scenario == "empty":
            names = []
        for a, artist in enumerate(names):
            entry = {"id": f"ar-{a}", "name": artist, "albumCount": len(titles), "coverArt": f"ar-{a}"}
            self.artists.append(entry)
            for b, title in enumerate(titles):
                album_id = f"al-{a}-{b}"
                songs = []
                for t, track in enumerate(tracks):
                    song = {"id": f"so-{a}-{b}-{t}", "title": track, "album": title, "artist": artist,
                            "albumId": album_id, "artistId": entry["id"], "coverArt": album_id, "track": t + 1,
                            "discNumber": 1, "year": 2001 + b * 4, "genre": "Fixture", "duration": 20 + 35 * t,
                            "suffix": "flac", "contentType": "audio/flac", "bitRate": 128}
                    songs.append(song)
                    self.songs[song["id"]] = song
                self.albums.append({"id": album_id, "name": title, "artist": artist, "artistId": entry["id"],
                                    "coverArt": album_id, "songCount": len(songs), "genre": "Fixture",
                                    "duration": sum(s["duration"] for s in songs), "year": 2001 + b * 4,
                                    "created": f"20{10 + b}-0{1 + a % 9}-01T00:00:00Z", "song": songs})
        everything = list(self.songs.values())
        self.playlists = [
            {"id": f"pl-{i}", "name": name, "owner": USER, "public": False, "songCount": len(entries),
             "duration": sum(s["duration"] for s in entries), "coverArt": f"pl-{i}", "entry": entries}
            for i, (name, entries) in enumerate([("Morning Coffee", everything[::29]), ("Long Drive", everything[::3][:120]),
                                                 (LONG[0] if scenario == "long" else "Focus", everything[5::41])])
        ] if everything else []


def without(item, key):
    return {k: v for k, v in item.items() if k != key}


def cover(name, size=320):
    """A PNG: two-colour gradient with rings, so crops and scaling are easy to see."""
    seed = hashlib.sha256(name.encode()).digest()
    a = colorsys.hsv_to_rgb(seed[0] / 255, .65, .85)
    b = colorsys.hsv_to_rgb((seed[0] / 255 + .12 + seed[1] / 700) % 1, .75, .35)
    ring = 6 + seed[2] % 10
    rows = bytearray()
    for y in range(size):
        rows.append(0)
        for x in range(size):
            k = (x + y) / (2 * size)
            shade = 1.18 if int(math.hypot(x - size / 2, y - size / 2) * ring / size) % 2 else .92
            rows += bytes(min(255, int(255 * shade * (p + (q - p) * k))) for p, q in zip(a, b))
    chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(bytes(rows), 1)) + chunk(b"IEND", b""))


def tone(song):
    """FLAC of the song's length (the app refuses WAV): a quiet note that differs per track."""
    pitch = 220 * 2 ** (int(song["id"].rsplit("-", 1)[1]) / 12)
    with tempfile.TemporaryDirectory() as folder:
        # A file, not a pipe: FFmpeg goes back to write the length into the header.
        path = Path(folder) / "tone.flac"
        subprocess.run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i",
                        f"sine=frequency={pitch:.2f}:sample_rate=44100:duration={song['duration']}", path], check=True)
        return path.read_bytes()


class Server(ThreadingHTTPServer):
    daemon_threads = True

    def handle_error(self, request, client_address):
        if not isinstance(sys.exception(), ConnectionError):  # the app drops connections when it moves on
            super().handle_error(request, client_address)


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass  # URLs carry tokens; stay quiet even for a demo account

    def reply(self, body, kind="application/json", status=200):
        total, extra = len(body), None
        wanted = self.headers.get("Range", "")
        if status == 200 and kind.startswith("audio/") and wanted.startswith("bytes="):
            first, _, last = wanted[6:].partition("-")
            start, end = int(first or 0), min(int(last) if last else total - 1, total - 1)
            if start < total:
                body, status, extra = body[start:end + 1], 206, f"bytes {start}-{end}/{total}"
        self.send_response(status)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        if kind.startswith("audio/"):
            self.send_header("Accept-Ranges", "bytes")
        if extra:
            self.send_header("Content-Range", extra)
        self.end_headers()
        try:
            self.wfile.write(body)
        except (BrokenPipeError, ConnectionResetError):
            self.close_connection = True

    def answer(self, status="ok", **fields):
        self.reply(json.dumps({"subsonic-response": {"status": status, "version": "1.16.1", "type": "navi5-fixture",
                                                     "serverVersion": "1", "openSubsonic": True, **fields}}).encode())

    def do_POST(self):
        self.rfile.read(int(self.headers.get("Content-Length") or 0))
        self.reply(b"{}", status=404)  # no API keys: the app stays with the password

    def do_GET(self):
        url = urlsplit(self.path)
        q = {k: v[0] for k, v in parse_qs(url.query, keep_blank_values=True).items()}
        call, library, scenario = url.path.rsplit("/", 1)[-1], self.server.library, self.server.scenario
        token = hashlib.md5((PASSWORD + q.get("s", "")).encode()).hexdigest()
        if not url.path.startswith("/rest/"):
            return self.reply(b"", status=404)
        if q.get("u") != USER or q.get("t") != token:
            return self.answer("failed", error={"code": 40, "message": "Wrong username or password"})
        if scenario == "slow":
            time.sleep(3)
        if scenario == "errors" and call not in ("ping", "getOpenSubsonicExtensions"):
            return self.reply(b"", status=500)
        find = lambda rows: next((r for r in rows if r["id"] == q.get("id")), None)
        missing = {"code": 70, "message": "Not found"}
        if call == "ping" or call == "scrobble":
            return self.answer()
        if call == "getOpenSubsonicExtensions":
            return self.answer(openSubsonicExtensions=[])
        if call == "getAlbumList2":
            rows = library.albums
            rows = sorted(rows, key=lambda r: r["created"], reverse=True) if q.get("type") == "newest" else \
                sorted(rows, key=lambda r: (r["name"].casefold(), r["artist"].casefold()))
            at = int(q.get("offset", 0))
            return self.answer(albumList2={"album": [without(r, "song") for r in rows[at:at + int(q.get("size", 10))]]})
        if call == "search3":
            needle = q.get("query", "").strip('" ').casefold()
            def page(rows, key, kind):
                at = int(q.get(kind + "Offset", 0))
                return [without(r, "song") for r in rows if needle in r[key].casefold()][at:at + int(q.get(kind + "Count", 20))]
            return self.answer(searchResult3={"artist": page(library.artists, "name", "artist"),
                                              "album": page(library.albums, "name", "album"),
                                              "song": page(list(library.songs.values()), "title", "song")})
        if call == "getArtist":
            row = find(library.artists)
            return self.answer(artist={**row, "album": [without(a, "song") for a in library.albums if a["artistId"] == row["id"]]}) \
                if row else self.answer("failed", error=missing)
        if call == "getTopSongs":
            return self.answer(topSongs={"song": [s for s in library.songs.values() if s["artist"] == q.get("artist")][:20]})
        if call == "getArtistInfo2":
            return self.answer(artistInfo2={})
        if call == "getAlbum":
            row = find(library.albums)
            return self.answer(album=row) if row else self.answer("failed", error=missing)
        if call == "getPlaylists":
            return self.answer(playlists={"playlist": [without(p, "entry") for p in library.playlists]})
        if call == "getPlaylist":
            row = find(library.playlists)
            return self.answer(playlist=row) if row else self.answer("failed", error=missing)
        if call == "getCoverArt":
            with self.server.lock:
                if q["id"] not in self.server.covers:
                    self.server.covers[q["id"]] = cover(q["id"])
            return self.reply(self.server.covers[q["id"]], "image/png")
        if call == "stream" and q.get("id") in library.songs:
            with self.server.lock:
                if q["id"] not in self.server.tones:
                    self.server.tones[q["id"]] = tone(library.songs[q["id"]])
            return self.reply(self.server.tones[q["id"]], "audio/flac")
        return self.answer("failed", error=missing)


def start(scenario):
    """Serves on a free loopback port from a daemon thread; returns the address."""
    server = Server(("127.0.0.1", 0), Handler)
    server.scenario, server.library, server.covers, server.tones, server.lock = \
        scenario, Library(scenario), {}, {}, threading.Lock()
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return f"http://127.0.0.1:{server.server_port}"
