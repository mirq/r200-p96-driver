#!/usr/bin/env python3
"""Generate the Workbench project icon of the Installer script.

    python3 install/make_install_icon.py Install-Radeon9200.info

A WBPROJECT DiskObject whose default tool is SYS:Utilities/Installer, with
the ToolTypes Installer reads (APPNAME, MINUSER). Same stream layout as
tools/make_card_icon.py, plus the default tool string:

    DiskObject 78 bytes, Image 20 bytes + planes (normal, then selected),
    DefaultTool LONG len + bytes, ToolTypes LONG (n+1)*4 + n * (LONG len, bytes)
"""

import struct
import sys

W, H, DEPTH = 40, 26, 2          # Workbench colours: 0 grey, 1 black, 2 white, 3 blue
DEFAULT_TOOL = "SYS:Utilities/Installer"
TOOLTYPES = ["APPNAME=Radeon9200", "MINUSER=AVERAGE"]


def picture(selected):
    """A card: a blue board with a black edge, gold-ish (white) contacts."""
    px = [[0] * W for _ in range(H)]
    for y in range(3, 20):
        for x in range(2, W - 2):
            edge = y in (3, 19) or x in (2, W - 3)
            px[y][x] = 1 if edge else 3
    for x in range(6, W - 6, 3):            # the PCI edge connector
        for y in range(20, 24):
            px[y][x] = 2
            px[y][x + 1] = 2
    for y in range(7, 15):                  # the chip
        for x in range(14, 26):
            px[y][x] = 1 if y in (7, 14) or x in (14, 25) else 2
    if selected:
        px = [[{0: 0, 1: 2, 2: 1, 3: 2}[c] for c in r] for r in px]
    return px


def image(px):
    bpr = ((W + 15) // 16) * 2
    planes = b""
    for p in range(DEPTH):
        for y in range(H):
            row = bytearray(bpr)
            for x in range(W):
                if (px[y][x] >> p) & 1:
                    row[x // 8] |= 0x80 >> (x % 8)
            planes += bytes(row)
    return struct.pack(">hhhhhIBBI", 0, 0, W, H, DEPTH, 1, 3, 0, 0) + planes


def string(s):
    b = s.encode("latin-1") + b"\0"
    return struct.pack(">I", len(b)) + b


def build():
    gadget = struct.pack(">IhhhhHHHIIIIIHI",
                         0, 0, 0, W, H + 1,
                         0x0006,            # GADGIMAGE | GADGHIMAGE
                         0x0003, 0x0001,
                         1, 1, 0, 0, 0, 0,
                         0)
    do = struct.pack(">HH", 0xE310, 1) + gadget + struct.pack(
        ">BBIIiiIII", 4, 0,                # WBPROJECT
        1, 1,                               # DefaultTool, ToolTypes present
        -0x80000000, -0x80000000,           # no position
        0, 0, 8192)
    assert len(do) == 78, len(do)
    data = do + image(picture(False)) + image(picture(True))
    data += string(DEFAULT_TOOL)
    data += struct.pack(">I", (len(TOOLTYPES) + 1) * 4)
    for t in TOOLTYPES:
        data += string(t)
    return data


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: make_install_icon.py <out.info>")
    with open(sys.argv[1], "wb") as f:
        f.write(build())


main()
