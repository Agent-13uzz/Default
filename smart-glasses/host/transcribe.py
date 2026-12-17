#!/usr/bin/env python3
"""Live captions for the DIY glasses, from a laptop (bench prototype).

Listens to the microphone, turns speech into text offline with Vosk, and
sends the text to the glasses over Bluetooth LE (Nordic UART Service).

Examples:
    python transcribe.py                  # mic -> captions on the glasses
    python transcribe.py --dry-run        # mic -> captions in the terminal only
    python transcribe.py --type           # type lines yourself (tests the display)
    python transcribe.py --list-mics      # show microphone device numbers
    python transcribe.py --mic 2 --contrast 80
"""

import argparse
import asyncio
import json
import queue
import sys
import threading
import time
import unicodedata

DEVICE_NAME = "CaptionGlasses"
NUS_SERVICE = "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
NUS_RX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"  # we write here
NUS_TX = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"  # glasses notify here

SAMPLE_RATE = 16000
PARTIAL_EVERY_S = 0.15  # send in-progress text at most this often
MAX_PARTIAL_CHARS = 200  # the glasses only show the tail anyway


def to_ascii(text: str) -> str:
    """The display font is ASCII only: turn 'café' into 'cafe', drop the rest."""
    text = text.replace("\u2019", "'").replace("\u2018", "'")
    text = text.replace("\u201c", '"').replace("\u201d", '"')
    text = unicodedata.normalize("NFKD", text)
    return text.encode("ascii", "ignore").decode("ascii").replace("\n", " ").strip()


# ---------------------------------------------------------------- outputs ----

class TerminalOutput:
    """Prints captions instead of sending them (--dry-run)."""

    async def send(self, message: str) -> None:
        kind, _, text = message.partition(":")
        if kind == "P":
            print(f"\r\033[K... {text[-100:]}", end="", flush=True)
        elif kind == "F":
            print(f"\r\033[K{text}", flush=True)

    async def close(self) -> None:
        pass


class GlassesOutput:
    """Sends protocol messages to the glasses, reconnecting when needed."""

    def __init__(self, name: str, contrast):
        self.name = name
        self.contrast = contrast
        self.client = None
        self.chunk = 20
        self.last_connect_try = 0.0

    async def connect(self) -> bool:
        from bleak import BleakClient, BleakScanner

        if time.monotonic() - self.last_connect_try < 3:
            return False
        self.last_connect_try = time.monotonic()
        print(f"Looking for '{self.name}'...", file=sys.stderr)
        device = await BleakScanner.find_device_by_filter(
            lambda d, adv: d.name == self.name
            or NUS_SERVICE in [u.lower() for u in adv.service_uuids],
            timeout=8.0,
        )
        if device is None:
            print("Not found. Is it powered on and not connected to something else?",
                  file=sys.stderr)
            return False

        client = BleakClient(device, disconnected_callback=self._on_disconnect)
        await client.connect()
        rx = client.services.get_characteristic(NUS_RX)
        self.chunk = max(20, min(rx.max_write_without_response_size, 240))
        await client.start_notify(NUS_TX, self._on_notify)
        self.client = client
        print(f"Connected to {device.name or device.address}", file=sys.stderr)
        if self.contrast is not None:
            await self._write(f"B:{self.contrast}")
        await self._write("S")  # glasses reply with battery status
        return True

    def _on_disconnect(self, _client) -> None:
        print("\nGlasses disconnected; will reconnect.", file=sys.stderr)
        self.client = None

    def _on_notify(self, _char, data: bytearray) -> None:
        print(f"\n[glasses] {data.decode(errors='replace').strip()}", file=sys.stderr)

    async def _write(self, message: str) -> None:
        payload = (message + "\n").encode("ascii")
        for i in range(0, len(payload), self.chunk):
            await self.client.write_gatt_char(
                NUS_RX, payload[i:i + self.chunk], response=False)

    async def send(self, message: str) -> None:
        try:
            if self.client is None or not self.client.is_connected:
                self.client = None
                if not await self.connect():
                    return
            await self._write(message)
        except Exception as exc:  # BLE errors: drop this message, reconnect later
            print(f"\nBLE error: {exc}", file=sys.stderr)
            self.client = None

    async def close(self) -> None:
        if self.client is not None and self.client.is_connected:
            await self.client.disconnect()


# ----------------------------------------------------------------- inputs ----

async def run_microphone(out, model_path, mic, lang) -> None:
    import sounddevice as sd
    from vosk import KaldiRecognizer, Model, SetLogLevel

    SetLogLevel(-1)
    print("Loading speech model (first run downloads ~40 MB)...", file=sys.stderr)
    model = Model(model_path) if model_path else Model(lang=lang)
    recognizer = KaldiRecognizer(model, SAMPLE_RATE)

    audio: "queue.Queue[bytes]" = queue.Queue(maxsize=50)

    def on_audio(indata, _frames, _time, status):
        if status:
            print(f"\n[audio] {status}", file=sys.stderr)
        try:
            audio.put_nowait(bytes(indata))
        except queue.Full:
            pass  # recognizer fell behind; drop audio instead of lagging

    def next_chunk():
        try:
            return audio.get(timeout=0.5)  # timeout lets Ctrl+C exit promptly
        except queue.Empty:
            return None

    def recognize(chunk: bytes):
        if recognizer.AcceptWaveform(chunk):
            return "F", json.loads(recognizer.Result()).get("text", "")
        return "P", json.loads(recognizer.PartialResult()).get("partial", "")

    last_partial, last_partial_time = "", 0.0
    with sd.RawInputStream(samplerate=SAMPLE_RATE, blocksize=SAMPLE_RATE // 10,
                           device=mic, dtype="int16", channels=1,
                           callback=on_audio):
        print("Listening. Ctrl+C to stop.", file=sys.stderr)
        while True:
            chunk = await asyncio.to_thread(next_chunk)
            if chunk is None:
                continue
            kind, text = await asyncio.to_thread(recognize, chunk)
            text = to_ascii(text)
            if kind == "F":
                if text:
                    await out.send(f"F:{text}")
                last_partial = ""
            elif text != last_partial and time.monotonic() - last_partial_time >= PARTIAL_EVERY_S:
                await out.send(f"P:{text[-MAX_PARTIAL_CHARS:]}")
                last_partial, last_partial_time = text, time.monotonic()


async def run_typing(out) -> None:
    print("Type a line and press Enter. '/clear' clears, '/b 80' sets brightness, "
          "'/status' asks for battery.", file=sys.stderr)
    loop = asyncio.get_running_loop()
    lines: "asyncio.Queue[str]" = asyncio.Queue()

    def reader():  # daemon thread, so a pending read never blocks exit
        for raw in sys.stdin:
            loop.call_soon_threadsafe(lines.put_nowait, raw)
        loop.call_soon_threadsafe(lines.put_nowait, None)

    threading.Thread(target=reader, daemon=True).start()
    while True:
        line = await lines.get()
        if line is None:
            return
        line = line.strip()
        if line == "/clear":
            await out.send("C")
        elif line.startswith("/b "):
            await out.send(f"B:{line[3:].strip()}")
        elif line == "/status":
            await out.send("S")
        elif line:
            await out.send(f"F:{to_ascii(line)}")


# ------------------------------------------------------------------- main ----

async def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--dry-run", action="store_true",
                        help="print captions here instead of sending them")
    parser.add_argument("--type", action="store_true",
                        help="send typed lines instead of speech")
    parser.add_argument("--list-mics", action="store_true", help="list input devices")
    parser.add_argument("--mic", type=int, help="input device number (see --list-mics)")
    parser.add_argument("--model", help="path to an unpacked Vosk model folder")
    parser.add_argument("--lang", default="en-us",
                        help="Vosk language to download if --model is not given")
    parser.add_argument("--name", default=DEVICE_NAME, help="glasses' Bluetooth name")
    parser.add_argument("--contrast", type=int, help="display brightness, 0-255")
    args = parser.parse_args()

    if args.list_mics:
        import sounddevice as sd
        print(sd.query_devices())
        return

    out = TerminalOutput() if args.dry_run else GlassesOutput(args.name, args.contrast)
    try:
        if not args.dry_run:
            await out.send("C")  # connects, then clears the screen
        if args.type:
            await run_typing(out)
        else:
            await run_microphone(out, args.model, args.mic, args.lang)
    finally:
        await out.close()


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        print()
