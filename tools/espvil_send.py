#!/usr/bin/env python3
"""Send files to espvil over Wi-Fi.

    espvil_send.py send a.lua b.lua
    espvil_send.py --via wifi ls
    espvil_send.py --via wifi get a.lua

Wi-Fi needs only the standard library (join the espvil-XXXX network first).
"""
import argparse
import sys
import urllib.error
import urllib.request
from pathlib import Path

WIFI_URL = "http://192.168.4.1"


def wifi(args):
    def call(path, data=None, method="GET"):
        req = urllib.request.Request(WIFI_URL + path, data=data, method=method)
        with urllib.request.urlopen(req, timeout=30) as r:
            return r.read()

    if args.cmd == "ls":
        print(call("/list").decode(), end="")
    for name in args.files:
        path = Path(name)
        if args.cmd == "send":
            call(f"/f/{urllib.request.quote(path.name)}", path.read_bytes(), "PUT")
        else:
            path.write_bytes(call(f"/f/{urllib.request.quote(path.name)}"))
        print(f"{args.cmd}: {path.name} OK")


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--via", choices=["wifi"], default="wifi")
    parser.add_argument("cmd", choices=["send", "get", "ls"])
    parser.add_argument("files", nargs="*")
    args = parser.parse_args()
    if args.cmd != "ls" and not args.files:
        parser.error("give at least one file")
    if args.cmd == "ls":
        args.files = []

    try:
        wifi(args)
    except urllib.error.HTTPError as e:
        sys.exit(f"error: {e.read().decode(errors='replace') or e}")
    except OSError as e:
        sys.exit(f"error: {e}")


if __name__ == "__main__":
    main()
