#!/usr/bin/env python3
"""Stand-in for the Windows companion: pairs with the board and sends test data.

Usage:
  fake_companion.py [--host deskyolk.local | --serial /dev/ttyUSB0] COMMAND

Commands:
  pair                       pair (type the code shown on the board)
  auth [--wrong-key]         authenticate with the stored key, then listen
  stats [--random]           stream PC stats once a second
  media --title T [--artist A] [--art img.png] [--paused]
  apps --demo                send three launcher slots with generated icons
  demo                       three apps, a long track with generated art, random stats;
                             answers media commands the way a real PC would
  listen                     authenticate and print what the board sends
  ota FIRMWARE.bin [--corrupt]
                             send a firmware update (Wi-Fi only); --corrupt flips
                             one byte after hashing, so the board must reject it
  soak [--cycles 100]        connect, authenticate, send new album art, disconnect,
                             repeatedly; prints the board's free heap each cycle

--moonraker URL sends a config message with the printer address after auth.
--printer KIND:NAME[:URL] (repeatable, up to 6) sends a printer list instead;
KIND is klipper or bambu, e.g. --printer klipper:Voron:http://voron.local.

After any command the session stays open, sends stats once a second so the
board keeps it, and prints commands from the board. Ctrl+C to quit.
The pairing key is kept in ~/.config/deskyolk/fake_companion.json.
"""
import argparse
import asyncio
import hashlib
import hmac
import json
import os
import random
import secrets
import struct
import sys
import threading
from pathlib import Path

KEY_FILE = Path.home() / ".config" / "deskyolk" / "fake_companion.json"
KIND_ART, KIND_ICON, KIND_OTA = 0x01, 0x02, 0x03
OTA_CHUNK = 4096


def mac_for(key: bytes, nonce: str) -> str:
    return hmac.new(key, nonce.encode() + b"deskbuddy-v1", hashlib.sha256).hexdigest()


def derive_key(code: int, client_nonce: str) -> bytes:
    return hmac.new(str(code).encode(), client_nonce.encode(), hashlib.sha256).digest()


def load_key() -> bytes | None:
    try:
        return bytes.fromhex(json.loads(KEY_FILE.read_text())["key"])
    except (OSError, KeyError, ValueError):
        return None


def save_key(key: bytes) -> None:
    KEY_FILE.parent.mkdir(parents=True, exist_ok=True)
    KEY_FILE.write_text(json.dumps({"key": key.hex()}))
    os.chmod(KEY_FILE, 0o600)


def rgb565(img) -> bytes:
    img = img.convert("RGB")
    out = bytearray()
    raw = img.tobytes()
    for i in range(0, len(raw), 3):
        r, g, b = raw[i], raw[i + 1], raw[i + 2]
        out += struct.pack("<H", ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3))
    return bytes(out)


def frame(kind: int, ident: int, payload: bytes) -> bytes:
    return struct.pack("<BI", kind, ident) + payload


class WsLink:
    def __init__(self, host: str, port: int):
        self.url = f"ws://{host}:{port}/ws"

    async def open(self):
        import websockets

        self.ws = await websockets.connect(self.url, max_size=None, ping_interval=None)

    async def send(self, obj):
        await self.ws.send(json.dumps(obj, separators=(",", ":")))

    async def send_binary(self, data: bytes):
        await self.ws.send(data)

    async def close(self):
        await self.ws.close()

    async def recv(self):
        while True:
            msg = await self.ws.recv()
            if isinstance(msg, str):
                return json.loads(msg)


class SerialLink:
    def __init__(self, port: str):
        self.port = port

    async def open(self):
        import serial

        self.ser = serial.Serial(self.port, 921600, timeout=0.2)
        self.ser.dtr = False  # do not reset the board
        self.ser.rts = False
        self.queue: asyncio.Queue = asyncio.Queue()
        loop = asyncio.get_running_loop()

        def reader():
            buf = b""
            while True:
                buf += self.ser.read(256)
                while b"\n" in buf:
                    line, buf = buf.split(b"\n", 1)
                    line = line.strip()
                    if line.startswith(b"{"):
                        try:
                            loop.call_soon_threadsafe(self.queue.put_nowait, json.loads(line))
                        except ValueError:
                            pass

        threading.Thread(target=reader, daemon=True).start()

    async def send(self, obj):
        self.ser.write(json.dumps(obj, separators=(",", ":")).encode() + b"\n")

    async def send_binary(self, data: bytes):
        print("  (binary frames are Wi-Fi only; skipped)")

    async def recv(self):
        return await self.queue.get()


async def expect(link, *types):
    while True:
        msg = await link.recv()
        print("<-", json.dumps(msg))
        if msg.get("t") in types or msg.get("t") == "error":
            return msg


async def handshake(link):
    hello = await expect(link, "hello")
    await link.send({"t": "hello", "v": 1, "client": "fake_companion", "ver": "0.0.0"})
    return hello


async def pair(link, hello):
    await link.send({"t": "pair_request", "client": "fake_companion"})
    reply = await expect(link, "pair_code")
    if reply.get("t") != "pair_code":
        sys.exit("pairing refused")
    code = int((await asyncio.to_thread(input, "Code on the board: ")).replace(" ", ""))
    client_nonce = secrets.token_hex(16)
    key = derive_key(code, client_nonce)
    await link.send({"t": "pair_confirm", "nonce": client_nonce, "mac": mac_for(key, hello["nonce"])})
    reply = await expect(link, "paired")
    if reply.get("t") != "paired":
        sys.exit("wrong code")
    save_key(key)
    print("paired; key saved to", KEY_FILE)


async def auth(link, hello, wrong=False):
    key = load_key()
    if key is None:
        sys.exit("no stored key: run 'pair' first")
    if wrong:
        key = bytes(32)
    await link.send({"t": "auth", "mac": mac_for(key, hello["nonce"])})
    reply = await expect(link, "auth_ok")
    if reply.get("t") != "auth_ok":
        sys.exit("unauthorized")


def random_stats():
    return {
        "t": "stats",
        "cpu_load": round(random.uniform(3, 95), 1),
        "cpu_temp": round(random.uniform(38, 82), 1),
        "gpu_load": round(random.uniform(0, 99), 1),
        "gpu_temp": round(random.uniform(35, 78), 1),
        "gpu_name": "Fake GPU 9000",
        "ram_used_mb": random.randint(6000, 30000),
        "ram_total_mb": 32768,
        "vram_used_mb": random.randint(500, 11000),
        "vram_total_mb": 12288,
    }


STEADY_STATS = {**random_stats(), "cpu_load": 12.0, "cpu_temp": 48.0, "gpu_load": 4.0, "gpu_temp": 41.0,
                "ram_used_mb": 14200, "vram_used_mb": 1800}


async def send_media(link, args):
    art_id = 0
    if args.art:
        from PIL import Image

        art_id = random.randint(1, 2**31)
        img = Image.open(args.art).resize((96, 96))
        await link.send_binary(frame(KIND_ART, art_id, rgb565(img)))
    await link.send({"t": "media", "title": args.title, "artist": args.artist, "app": "Spotify",
                     "playing": not args.paused, "position": 42, "duration": 215, "volume": 40,
                     "art_id": art_id})


async def send_demo_apps(link):
    from PIL import Image, ImageDraw

    apps = DEMO_APPS
    entries = []
    for slot, (name, color) in enumerate(apps):
        icon_id = 100 + slot
        img = Image.new("RGB", (48, 48), (0, 0, 0))
        ImageDraw.Draw(img).rounded_rectangle((0, 0, 47, 47), radius=10, fill=color)
        await link.send_binary(frame(KIND_ICON, icon_id, rgb565(img)))
        entries.append({"slot": slot, "name": name, "icon_id": icon_id})
    await link.send({"t": "apps", "apps": entries})


DEMO_APPS = [("Spotify", (30, 215, 96)), ("WhatsApp", (37, 211, 102)), ("Gmail", (234, 67, 53))]


def demo_art():
    from PIL import Image

    img = Image.new("RGB", (96, 96))
    px = img.load()
    for y in range(96):
        for x in range(96):
            px[x, y] = (40 + x * 2, 30 + y, 160 - x)
    return img


async def run_demo(link):
    from PIL import Image, ImageDraw

    entries = []
    for slot, (name, color) in enumerate(DEMO_APPS):
        img = Image.new("RGB", (48, 48), (28, 28, 30))
        d = ImageDraw.Draw(img)
        d.rounded_rectangle((0, 0, 47, 47), radius=11, fill=color)
        d.text((18, 14), name[0], fill=(255, 255, 255), font_size=20)
        await link.send_binary(frame(KIND_ICON, 200 + slot, rgb565(img)))
        entries.append({"slot": slot, "name": name, "icon_id": 200 + slot})
    await link.send({"t": "apps", "apps": entries})
    art_id = random.randint(1, 2**31)
    await link.send_binary(frame(KIND_ART, art_id, rgb565(demo_art())))
    state = {"title": "A Very Long Song Title That Will Not Fit On One Line At All",
             "artist": "The Placeholder Orchestra", "app": "Spotify", "playing": True,
             "position": 42, "duration": 215, "volume": 40, "art_id": art_id}
    return state


async def recv_quiet(link, *types, timeout=20):
    while True:
        msg = await asyncio.wait_for(link.recv(), timeout)
        if msg.get("t") in types or msg.get("t") == "error":
            return msg


async def send_chunk(link, data, tries=5):
    """Send one OTA chunk and wait for its ack. The board's WebSocket stack
    occasionally loses a fragment of a large frame, so a chunk with no ack is
    sent again; the board acknowledges a repeat of its last chunk without
    writing it twice."""
    for _ in range(tries):
        await link.send_binary(data)
        try:
            return await recv_quiet(link, "ota_progress", timeout=3)
        except asyncio.TimeoutError:
            print("  no ack, resending chunk")
    sys.exit("board stopped acknowledging chunks")


async def run_ota(link, path, corrupt):
    image = bytearray(Path(path).read_bytes())
    digest = hashlib.sha256(image).hexdigest()
    if corrupt:
        image[len(image) // 2] ^= 0xFF
    print(f"sending {len(image)} bytes, sha256 {digest}{' (corrupted)' if corrupt else ''}")
    await link.send({"t": "ota_begin", "size": len(image), "sha256": digest})
    reply = await recv_quiet(link, "ota_progress")
    if reply.get("t") != "ota_progress":
        sys.exit(f"board refused: {reply}")
    shown = -1
    for off in range(0, len(image), OTA_CHUNK):
        reply = await send_chunk(link, frame(KIND_OTA, off, bytes(image[off:off + OTA_CHUNK])))
        if reply.get("t") != "ota_progress":
            sys.exit(f"board stopped the update at {off}: {reply}")
        if reply["pct"] // 10 != shown:
            shown = reply["pct"] // 10
            print(f"  {reply['pct']}%")
    await link.send({"t": "ota_end"})
    reply = await recv_quiet(link, "ota_done")
    print("<-", json.dumps(reply))
    if reply.get("t") != "ota_done":
        sys.exit(1)
    print("board is restarting into the new firmware")


async def run_soak(args):
    heaps = []
    for i in range(args.cycles):
        link = WsLink(args.host, args.port)
        await link.open()
        hello = await recv_quiet(link, "hello")
        await link.send({"t": "hello", "v": 1, "client": "fake_companion", "ver": "0.0.0"})
        await link.send({"t": "auth", "mac": mac_for(load_key(), hello["nonce"])})
        if (await recv_quiet(link, "auth_ok")).get("t") != "auth_ok":
            sys.exit("unauthorized: run 'pair' first")
        state = await recv_quiet(link, "state")
        heaps.append(state["heap"])
        art_id = random.randint(1, 2**31)
        img = demo_art().rotate(i * 7)
        await link.send_binary(frame(KIND_ART, art_id, rgb565(img)))
        await link.send({"t": "media", "title": f"Soak {i + 1}", "artist": "fake_companion", "app": "Spotify",
                         "playing": True, "position": 0, "duration": 200, "volume": 40, "art_id": art_id})
        await link.send(random_stats())
        await asyncio.sleep(1.0)
        await link.close()
        await asyncio.sleep(0.5)
        print(f"cycle {i + 1:3d}: free heap {state['heap']}")
    # The first cycles warm caches (LittleFS, LVGL image); compare from cycle 5.
    base = heaps[min(4, len(heaps) - 1)]
    drift = base - heaps[-1]
    print(f"start {base}, end {heaps[-1]}, min {min(heaps)}, drift {drift} bytes")
    print("PASS" if drift <= 4096 else "FAIL: heap fell more than 4 KB")


async def run(args):
    if args.cmd == "soak":
        return await run_soak(args)
    link = SerialLink(args.serial) if args.serial else WsLink(args.host, args.port)
    await link.open()
    hello = await handshake(link)
    if hello.get("t") != "hello":
        sys.exit(f"board said {hello}")

    if args.cmd == "pair":
        await pair(link, hello)
    else:
        await auth(link, hello, getattr(args, "wrong_key", False))

    if args.cmd == "ota":
        return await run_ota(link, args.firmware, args.corrupt)

    if args.printer:
        printers = []
        for spec in args.printer[:6]:
            kind, _, rest = spec.partition(":")
            name, _, url = rest.partition(":")
            printers.append({"kind": kind, "name": name or kind.title(), "url": url,
                             "key": args.moonraker_key if kind == "klipper" else ""})
        await link.send({"t": "config", "printers": printers})
    elif args.moonraker is not None:
        await link.send({"t": "config", "moonraker": {"url": args.moonraker, "key": args.moonraker_key}})

    if args.cmd == "media":
        await send_media(link, args)
    elif args.cmd == "apps":
        await send_demo_apps(link)
    media = await run_demo(link) if args.cmd == "demo" else None
    if media:
        await link.send({"t": "media", **media})

    async def printer():
        while True:
            msg = await link.recv()
            print("<-", json.dumps(msg))
            if media and msg.get("t") == "cmd":
                c = msg.get("cmd")
                if c == "media.playpause":
                    media["playing"] = not media["playing"]
                elif c in ("media.next", "media.prev"):
                    media["position"] = 0
                elif c == "media.volume":
                    media["volume"] = msg.get("value", media["volume"])
                await link.send({"t": "media", **media})

    async def ticker():
        n = 0
        while True:
            rnd = getattr(args, "random", False) or args.cmd == "demo"
            await link.send(random_stats() if rnd else STEADY_STATS)
            n += 1
            if media and media["playing"]:
                media["position"] = min(media["position"] + 1, media["duration"])
                if n % 5 == 0:
                    await link.send({"t": "media", **media})
            await asyncio.sleep(1)

    await asyncio.gather(printer(), ticker())


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--host", default="deskyolk.local")
    p.add_argument("--port", type=int, default=81)
    p.add_argument("--serial", help="use USB serial instead of Wi-Fi, e.g. /dev/ttyUSB0")
    p.add_argument("--moonraker", metavar="URL", help="after auth, send config with this Moonraker URL "
                   "(e.g. http://printer.local:7125; an empty string clears it)")
    p.add_argument("--printer", action="append", metavar="KIND:NAME[:URL]",
                   help="after auth, send this printer list (repeatable, up to 6; wins over --moonraker)")
    p.add_argument("--moonraker-key", default="", help="optional Moonraker API key")
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("pair")
    a = sub.add_parser("auth")
    a.add_argument("--wrong-key", action="store_true")
    s = sub.add_parser("stats")
    s.add_argument("--random", action="store_true")
    m = sub.add_parser("media")
    m.add_argument("--title", required=True)
    m.add_argument("--artist", default="Unknown Artist")
    m.add_argument("--art")
    m.add_argument("--paused", action="store_true")
    ap = sub.add_parser("apps")
    ap.add_argument("--demo", action="store_true", required=True)
    sub.add_parser("demo")
    sub.add_parser("listen")
    o = sub.add_parser("ota")
    o.add_argument("firmware")
    o.add_argument("--corrupt", action="store_true")
    sk = sub.add_parser("soak")
    sk.add_argument("--cycles", type=int, default=100)
    args = p.parse_args()
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
