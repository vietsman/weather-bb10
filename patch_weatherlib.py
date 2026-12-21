#!/usr/bin/env python3
"""Patch the three AccuWeather URLs in libweatherlib.so.1 to point at the mock server.

The stock library builds its requests from three format strings:

  http://rimbb10.accu-weather.com/widget/rimbb10/weather-data.asp?latitude=%.2f&longitude=%.2f&langid=%d&metric=%d
  http://rimbb10.accu-weather.com/widget/rimbb10/weather-data.asp?location=%s&langid=%d&metric=%d
  http://rimbb10.accu-weather.com/widget/rimbb10/city-find.asp?location=%s&langid=%d

We keep the path and query format, and only replace the 24-byte host
`rimbb10.accu-weather.com` with `192.168.0.101:8091` (the machine running
mock/weather_server.py; the phone reaches it on the same Wi-Fi). The replacement
is shorter, so the path is shifted down and the literal NUL-padded inside its own
bytes; the next string in the pool is never touched.

The original .so is never modified; the patched copy goes to patched/.
"""
import pathlib
import struct
import sys

SRC = pathlib.Path("/Users/alex/Documents/app-world/weather-app/binaries/libweatherlib.so.1")
DST = pathlib.Path(__file__).resolve().parent / "patched/libweatherlib.so.1"

OLD_HOST = b"rimbb10.accu-weather.com"
NEW_HOST = b"192.168.0.101:8091"


def vaddr_to_offset(data: bytes, addr: int):
    e_phoff = struct.unpack_from("<I", data, 28)[0]
    e_phentsize = struct.unpack_from("<H", data, 42)[0]
    e_phnum = struct.unpack_from("<H", data, 44)[0]
    for i in range(e_phnum):
        o = e_phoff + i * e_phentsize
        p_type, p_offset, p_vaddr, _, p_filesz, _, _, _ = struct.unpack_from("<8I", data, o)
        if p_type == 1 and p_vaddr <= addr < p_vaddr + p_filesz:
            return p_offset + (addr - p_vaddr)
    return None


def main() -> int:
    data = bytearray(SRC.read_bytes())
    patched = 0
    pos = 0
    while True:
        pos = data.find(OLD_HOST, pos)
        if pos == -1:
            break
        # only host occurrences that begin an http:// URL are the API strings
        before = bytes(data[pos - 7:pos])
        if before != b"http://":
            pos += len(OLD_HOST)
            continue
        end = data.find(b"\x00", pos)
        if end == -1:
            print("unterminated string", file=sys.stderr)
            return 1
        old_len = end - pos
        tail = bytes(data[pos + len(OLD_HOST):end])  # "/widget/..."
        new_literal = NEW_HOST + tail
        if len(new_literal) > old_len:
            print("replacement longer than original", file=sys.stderr)
            return 1
        data[pos:end] = new_literal + b"\x00" * (old_len - len(new_literal))
        print(f"{pos:#08x}: host {OLD_HOST.decode()} -> {NEW_HOST.decode()} ({len(tail)} bytes of path kept)")
        patched += 1
        pos += len(OLD_HOST)
    if patched != 3:
        print(f"expected 3 URL literals, patched {patched}", file=sys.stderr)
        return 1
    DST.parent.mkdir(parents=True, exist_ok=True)
    DST.write_bytes(data)
    import hashlib
    print(f"wrote {DST} sha256={hashlib.sha256(data).hexdigest()}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
