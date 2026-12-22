#!/usr/bin/env python3
"""Send files to espvil over Wi-Fi or BLE.

    espvil_send.py send a.lua b.lua            # asks which method to use
    espvil_send.py --via ble send a.lua
    espvil_send.py --via wifi ls
    espvil_send.py --via wifi get a.lua

Wi-Fi needs only the standard library (join the espvil-XXXX network first).
BLE needs: pip install bleak
"""
import argparse
import asyncio
import struct
import sys
import urllib.error
import urllib.request
import zlib
from pathlib import Path

WIFI_URL = "http://192.168.4.1"
SVC = "e5b10001-7a3c-4c8e-9f21-657370766c00"
RX = "e5b10002-7a3c-4c8e-9f21-657370766c00"
TX = "e5b10003-7a3c-4c8e-9f21-657370766c00"

PUT_BEGIN, PUT_DATA, PUT_END, ABORT, LIST, GET = range(1, 7)
ERRORS = {1: "bad request (check the file name)", 2: "rejected (name, size or drive busy)",
          3: "not found", 4: "failed"}


class DeviceError(Exception):
    pass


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


class Ble:
    def __init__(self, client):
        self.client = client
        self.replies = asyncio.Queue()

    async def request(self, op, payload=b"", end_ok=False):
        await self.client.write_gatt_char(RX, bytes([op]) + payload, response=True)
        reply = await asyncio.wait_for(self.replies.get(), 30)
        if reply[0] != op | 0x80:
            raise DeviceError("unexpected reply")
        if reply[1] == 3 and end_ok:
            return None
        if reply[1]:
            raise DeviceError(ERRORS.get(reply[1], f"error {reply[1]}"))
        return reply[2:]

    async def send(self, path):
        data = path.read_bytes()
        await self.request(PUT_BEGIN, struct.pack("<II", len(data), zlib.crc32(data))
                           + path.name.encode())
        rx = self.client.services.get_characteristic(RX)
        chunk = max(20, rx.max_write_without_response_size) - 5
        for off in range(0, len(data), chunk):
            await self.request(PUT_DATA, struct.pack("<I", off) + data[off:off + chunk])
        await self.request(PUT_END)

    async def get(self, path):
        data = bytearray()
        while True:
            reply = await self.request(GET, struct.pack("<I", len(data)) + path.name.encode())
            total = struct.unpack_from("<I", reply)[0]
            data += reply[4:]
            if len(data) >= total:
                break
            if len(reply) == 4:
                raise DeviceError("download stalled")
        path.write_bytes(data)

    async def ls(self):
        index = 0
        while (reply := await self.request(LIST, struct.pack("<H", index), end_ok=True)) is not None:
            print(f"{struct.unpack_from('<I', reply)[0]:>8}  {reply[4:].decode()}")
            index += 1


async def ble(args):
    from bleak import BleakClient, BleakScanner

    device = await BleakScanner.find_device_by_filter(
        lambda d, adv: SVC in adv.service_uuids, timeout=15)
    if device is None:
        raise DeviceError("espvil not found; select 'BLE' on the device first")

    async with BleakClient(device) as client:
        link = Ble(client)
        await client.start_notify(TX, lambda _, d: link.replies.put_nowait(bytes(d)))
        print("Connected. If asked, enter the passkey shown on the device.")
        if args.cmd == "ls":
            await link.ls()
        for name in args.files:
            await getattr(link, args.cmd)(Path(name))
            print(f"{args.cmd}: {Path(name).name} OK")


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--via", choices=["wifi", "ble"])
    parser.add_argument("cmd", choices=["send", "get", "ls"])
    parser.add_argument("files", nargs="*")
    args = parser.parse_args()
    if args.cmd != "ls" and not args.files:
        parser.error("give at least one file")
    if args.cmd == "ls":
        args.files = []

    via = args.via
    while via not in ("wifi", "ble"):
        via = input("Upload method [wifi/ble]: ").strip().lower()

    try:
        if via == "wifi":
            wifi(args)
        else:
            asyncio.run(ble(args))
    except urllib.error.HTTPError as e:
        sys.exit(f"error: {e.read().decode(errors='replace') or e}")
    except (DeviceError, OSError, asyncio.TimeoutError) as e:
        sys.exit(f"error: {e}")


if __name__ == "__main__":
    main()
