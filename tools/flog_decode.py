#!/usr/bin/env python3
"""Decode the FLASH_PRINTF_MODE log ring (see src/sws_printf.c).

Read the ring off the chip first, e.g. with Telink BDT's TC.exe:
    TC ac
    TC rf 74000 8192 -o flog.bin
then:
    python flog_decode.py flog.bin

Record: 0xA5, text length, seq (u16 LE), uptime seconds (u32 LE), text.
Each 4K sector is walked until the first byte that is not 0xA5; records from
all sectors are printed in sequence order (seq wraps at 65536).
"""
import struct
import sys

SECTOR = 0x1000
HDR = 8


def records(data):
    out = []
    for base in range(0, len(data), SECTOR):
        a = base
        while a + HDR <= base + SECTOR and data[a] == 0xA5:
            n = data[a + 1]
            seq, up = struct.unpack_from("<HI", data, a + 2)
            text = data[a + HDR:a + HDR + n].decode("ascii", "replace")
            out.append((seq, up, text))
            a += HDR + n
    return out


def main():
    data = open(sys.argv[1], "rb").read()
    recs = records(data)
    if not recs:
        print("log is empty")
        return
    # Order by seq, allowing for one wrap: start after the largest gap.
    recs.sort()
    gaps = [(recs[(i + 1) % len(recs)][0] - recs[i][0]) % 65536 for i in range(len(recs))]
    start = (max(range(len(recs)), key=lambda i: gaps[i]) + 1) % len(recs)
    recs = recs[start:] + recs[:start]
    for seq, up, text in recs:
        print(f"{seq:5d} {up // 3600:3d}:{up // 60 % 60:02d}:{up % 60:02d}  {text}")


if __name__ == "__main__":
    main()
