#!/usr/bin/env python3
# Navi5 host app — build it, start the fixture server, run the app on this Mac.
# SPDX-License-Identifier: GPL-3.0-or-later
"""python3 tools/host-app/run.py [--scenario NAME] [options]; see README.md."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True
import fixture_server

HERE = Path(__file__).resolve().parent
OUT = HERE.parents[1] / "build/host-app"


def main():
    parser = argparse.ArgumentParser(
        description="Run Navi5 in a window on this Mac.", formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="scenarios:\n" + "\n".join(f"  {k:9} {v}" for k, v in fixture_server.SCENARIOS.items()))
    parser.add_argument("--scenario", choices=fixture_server.SCENARIOS, default="library")
    parser.add_argument("--4k", dest="uhd", action="store_true", help="3840x2160 canvas, as on a 4K TV")
    parser.add_argument("--language", type=int, default=1, help="console language id (default 1, English)")
    parser.add_argument("--lan", action="store_true", help="login: allow the QR phone sign-in, which listens on your LAN")
    parser.add_argument("--script", default="", help='steps such as "down cross wait:500 shot:album quit"')
    parser.add_argument("--headless", action="store_true", help="hidden window, for scripts")
    parser.add_argument("--shots", type=Path, default=OUT / "shots", help="folder for captures")
    parser.add_argument("--no-build", action="store_true")
    args = parser.parse_args()
    if sys.platform != "darwin":
        parser.error("macOS only for now")
    if not args.no_build:
        subprocess.run(["make", "-s", "-C", HERE, f"-j{os.cpu_count()}"], check=True)

    server = fixture_server.start("library" if args.scenario in ("login", "offline") else args.scenario)
    # One profile per run, so runs side by side never share or inherit state.
    profile = OUT / "profiles" / f"{args.scenario}-{os.getpid()}"
    data = profile / "download0/navi5"
    data.mkdir(parents=True)
    if args.scenario == "login":
        print(f"server {server}  user {fixture_server.USER}  password {fixture_server.PASSWORD}", flush=True)
    else:
        saved = {"server": "http://127.0.0.1:9" if args.scenario == "offline" else server,
                 "user": fixture_server.USER, "password": fixture_server.PASSWORD}
        (data / "login.json").write_text(json.dumps(saved))
    args.shots.mkdir(parents=True, exist_ok=True)
    command = [OUT / "navi5-host", "--language", str(args.language), "--shots", args.shots, "--script",
               args.script.replace("{server}", server)]
    command += ["--headless"] * args.headless + ["--4k"] * args.uhd
    try:
        return subprocess.run(command, env={**os.environ, "NAVI5_HOST_PROFILE": str(profile),
                                            "NAVI5_HOST_LAN": "1" if args.lan else "0"}).returncode
    except KeyboardInterrupt:
        return 0
    finally:
        shutil.rmtree(profile, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
