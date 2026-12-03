#!/usr/bin/env python3
"""send_program.py -- upload a program image to the 27_CPU_GPU UART loader.

The FPGA side is `27_CPU_GPU/program_loader.sv`; the exact wire format is
documented in that file and in `27_CPU_GPU/GPU_extension.md` section 11.

    'R' 'V' 'P' '1' | base u32 | length u32 | checksum u32 | payload
    (every u32 is little endian; checksum = sum of the payload's little-endian
    32-bit words, final word zero padded, mod 2^32)

The input file uses the same format as `$readmemh`: whitespace-separated
hexadecimal 32-bit words, `//` and `/* */` comments allowed. Each word is sent
as four bytes, LSB first, because the RV32 CPU and the SDRAM are little endian.
The FPGA never parses ASCII.

Examples
--------
    # what would be sent, without opening a port
    python3 27_CPU_GPU/tools/send_program.py 27_CPU_GPU/sim/prog/text.hex --dry-run

    # real transfer (115200 8N1, no flow control)
    python3 27_CPU_GPU/tools/send_program.py my_app.hex -p /dev/cu.usbserial-XXXX

    # keep the port open after 'K' and capture the application's own output
    python3 27_CPU_GPU/tools/send_program.py my_app.hex -p /dev/cu.usbserial-XXXX \
        --listen 3

Requires pyserial for a real transfer (`python3 -m pip install pyserial`).
Exit status: 0 on 'K', 1 on an 'E' reply, 2 on a host-side error.
"""

from __future__ import annotations

import argparse
import struct
import sys
import time
from pathlib import Path

MAGIC = b"RVP1"
APP_BASE = 0x0008_0000
APP_REGION_BYTES = 0x0007_8000        # CPU 0x0008_0000 .. 0x007F_FFFF
DEFAULT_BAUD = 115_200
ACK = 0x4B                            # 'K'
NAK = 0x45                            # 'E'

ERROR_TEXT = {
    1: "bad magic ('RVP1' expected)",
    2: "base address rejected (the loader only accepts 0x00080000)",
    3: "length rejected (0, or larger than the 480 KiB application region)",
    4: "checksum mismatch",
    7: "receive timeout (a gap longer than 200 ms mid-transfer)",
}


class HostError(Exception):
    """A problem on this side of the cable (bad file, bad arguments, ...)."""


def strip_comments(text: str) -> str:
    """Remove // and /* */ comments, leaving every other character in place."""
    out = []
    i = 0
    n = len(text)
    while i < n:
        if text.startswith("/*", i):
            end = text.find("*/", i + 2)
            if end < 0:
                raise HostError("unterminated /* comment in image file")
            i = end + 2
        elif text.startswith("//", i):
            end = text.find("\n", i)
            i = n if end < 0 else end
        else:
            out.append(text[i])
            i += 1
    return "".join(out)


def load_image(path: Path) -> bytes:
    """Parse a $readmemh-style hex file into little-endian payload bytes."""
    try:
        text = path.read_text()
    except OSError as exc:
        raise HostError(f"cannot read {path}: {exc}") from exc

    words = strip_comments(text).split()
    if not words:
        raise HostError(f"{path} contains no data")

    payload = bytearray()
    for token in words:
        if token.startswith("@"):                 # $readmemh address directive
            try:
                addr = int(token[1:], 16)
            except ValueError as exc:
                raise HostError(f"bad address directive {token!r}") from exc
            if addr != len(payload):
                raise HostError(
                    f"{token}: sparse images are not supported "
                    f"(expected offset 0x{len(payload):X})")
            continue
        try:
            value = int(token, 16)
        except ValueError as exc:
            raise HostError(f"{token!r} is not a hexadecimal word") from exc
        if not 0 <= value <= 0xFFFF_FFFF:
            raise HostError(f"{token!r} does not fit in 32 bits")
        payload += struct.pack("<I", value)

    if len(payload) > APP_REGION_BYTES:
        raise HostError(
            f"image is {len(payload)} bytes, the application region holds "
            f"{APP_REGION_BYTES} (0x{APP_REGION_BYTES:X})")
    return bytes(payload)


def checksum(payload: bytes) -> int:
    """Sum of little-endian 32-bit words, last word zero padded, mod 2^32."""
    total = 0
    for i in range(0, len(payload), 4):
        total = (total + int.from_bytes(payload[i:i + 4].ljust(4, b"\0"),
                                        "little")) & 0xFFFF_FFFF
    return total


def build_frame(payload: bytes, base: int) -> bytes:
    if base != APP_BASE:
        raise HostError(f"base must be 0x{APP_BASE:08X}, not 0x{base:08X}")
    if not payload:
        raise HostError("empty image")
    if len(payload) > APP_REGION_BYTES:
        raise HostError("image larger than the application region")
    header = MAGIC + struct.pack("<III", base, len(payload),
                                 checksum(payload))
    return header + payload


def describe(frame: bytes) -> None:
    print(f"  magic      : {frame[0:4]!r}")
    print(f"  base       : 0x{int.from_bytes(frame[4:8], 'little'):08X}")
    print(f"  length     : {int.from_bytes(frame[8:12], 'little')} bytes")
    print(f"  checksum   : 0x{int.from_bytes(frame[12:16], 'little'):08X}")
    print(f"  frame size : {len(frame)} bytes "
          f"({len(frame)} B at 115200 8N1, ~{len(frame) * 10 / DEFAULT_BAUD:.2f} s)")


def listen_after_ack(ser, seconds: float) -> int:
    """Read and print whatever the FPGA sends in the window after 'K'.

    program_loader.sv raises app_ready in the same cycle it queues the 'K'
    reply, so the CPU is released before that byte has finished shifting out
    and an application's own output follows it almost immediately. That output
    would be lost if the port were closed on 'K', so --listen keeps reading
    here instead.
    """
    print(f"listening for {seconds:g} s after the ack ...")
    deadline = time.time() + seconds
    data = bytearray()
    while time.time() < deadline:
        chunk = ser.read(1)
        if chunk:
            data += chunk

    if not data:
        print("device: no application output in the listen window")
        return 0

    text = data.decode("ascii", "backslashreplace")
    print(f"device: {len(data)} byte(s) after the ack")
    print(f"  text: {text!r}")
    print(f"  hex : {data.hex(' ')}")
    return 0


def send(port: str, baud: int, frame: bytes, ack_timeout: float,
         listen_s: float = 0.0) -> int:
    try:
        import serial  # pyserial
    except ImportError:
        raise HostError(
            "pyserial is not installed: python3 -m pip install pyserial")

    try:
        ser = serial.Serial(port, baud, timeout=0.1, write_timeout=10)
    except Exception as exc:                       # serial.SerialException
        raise HostError(f"cannot open {port}: {exc}") from exc

    with ser:
        ser.reset_input_buffer()
        print(f"sending {len(frame)} bytes to {port} at {baud} 8N1 ...")
        sent = 0
        step = 4096
        while sent < len(frame):
            chunk = frame[sent:sent + step]
            written = ser.write(chunk)
            if written is None:
                written = 0
            sent += written
            if written == 0:
                raise HostError("serial write made no progress (port closed?)")
            print(f"\r  {sent}/{len(frame)} bytes", end="", flush=True)
        print()

        print("waiting for the FPGA reply ...")
        deadline = time.time() + ack_timeout
        while time.time() < deadline:
            reply = ser.read(1)
            if not reply:
                continue
            code = reply[0]
            if code == ACK:
                print("device: OK ('K') - image written and CPU released")
                if listen_s > 0.0:
                    return listen_after_ack(ser, listen_s)
                return 0
            if code == NAK:
                extra = ser.read(1)
                err = extra[0] if extra else None
                if err is None:
                    print("device: FAIL ('E') with no error code")
                else:
                    print(f"device: FAIL ('E', {err}) - "
                          f"{ERROR_TEXT.get(err, 'unknown error code')}")
                print("the CPU was NOT released; fix the image and send again")
                return 1
            print(f"device: ignoring unexpected byte 0x{code:02X} "
                  f"({code!r})")

        print("no reply before the timeout; the CPU was NOT released")
        print("check: port, 115200 baud, that the bitstream is the CPU+GPU "
              "design, and that S1 was released after power-up")
        return 1


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(
        description="Send a $readmemh-style image to the 27_CPU_GPU UART "
                    "program loader.")
    parser.add_argument("image", type=Path, help="$readmemh hex file")
    parser.add_argument("-p", "--port", help="serial port, e.g. "
                                             "/dev/cu.usbserial-XXXX")
    parser.add_argument("-b", "--baud", type=int, default=DEFAULT_BAUD,
                        help=f"baud rate (default {DEFAULT_BAUD})")
    parser.add_argument("--base", type=lambda s: int(s, 0), default=APP_BASE,
                        help="load address (the loader accepts only "
                             "0x00080000)")
    parser.add_argument("--ack-timeout", type=float, default=30.0,
                        help="seconds to wait for the reply (default 30)")
    parser.add_argument("--listen", type=float, default=0.0, metavar="SECONDS",
                        help="keep the port open for SECONDS after the 'K' "
                             "ack and print everything the application sends "
                             "(default 0: close as soon as 'K' arrives)")
    parser.add_argument("--dry-run", action="store_true",
                        help="print the frame that would be sent and exit")
    args = parser.parse_args(argv)

    try:
        payload = load_image(args.image)
        frame = build_frame(payload, args.base)
        print(f"image {args.image}: {len(payload)} bytes, "
              f"{len(payload) / 4:.2f} words")
        describe(frame)
        if args.dry_run:
            print(f"  first 16 bytes: {frame[:16].hex(' ')}")
            print("dry run: nothing was sent")
            return 0
        if not args.port:
            parser.error("--port is required unless --dry-run is given")
        return send(args.port, args.baud, frame, args.ack_timeout, args.listen)
    except HostError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
