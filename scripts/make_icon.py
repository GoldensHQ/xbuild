#!/usr/bin/env python3
"""Generate packaging/xbuild.png (256x256 RGBA app icon) with no dependencies."""
import math
import struct
import zlib

SIZE = 256
SS = 4  # supersampling factor
BG = (31, 41, 55)
FG = (255, 255, 255)
ACCENT = (96, 165, 250)


def inside(x, y, radius):
    """Rounded square of side SIZE with the given corner radius."""
    h = SIZE / 2
    dx = max(abs(x - h) - (h - radius), 0.0)
    dy = max(abs(y - h) - (h - radius), 0.0)
    if dx == 0.0 and dy == 0.0:
        return True
    return math.hypot(dx, dy) <= radius


def on_line(x, y, p0, p1, half_width):
    x0, y0 = p0
    x1, y1 = p1
    vx, vy = x1 - x0, y1 - y0
    wx, wy = x - x0, y - y0
    t = max(0.0, min(1.0, (wx * vx + wy * vy) / (vx * vx + vy * vy)))
    return math.hypot(wx - t * vx, wy - t * vy) <= half_width


pixels = bytearray()
for py in range(SIZE):
    pixels.append(0)  # PNG row filter: none
    for px in range(SIZE):
        r = g = b = a = 0.0
        for sy in range(SS):
            for sx in range(SS):
                x = px + (sx + 0.5) / SS
                y = py + (sy + 0.5) / SS
                if not inside(x, y, 56):
                    continue
                colour = BG
                if on_line(x, y, (74, 74), (182, 182), 17):
                    colour = ACCENT
                if on_line(x, y, (182, 74), (74, 182), 17):
                    colour = FG
                r += colour[0]
                g += colour[1]
                b += colour[2]
                a += 1
        n = SS * SS
        if a:
            pixels.extend((int(r / a), int(g / a), int(b / a), int(255 * a / n)))
        else:
            pixels.extend((0, 0, 0, 0))


def chunk(tag, data):
    return (
        struct.pack(">I", len(data))
        + tag
        + data
        + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
    )


png = b"\x89PNG\r\n\x1a\n"
png += chunk(b"IHDR", struct.pack(">IIBBBBB", SIZE, SIZE, 8, 6, 0, 0, 0))
png += chunk(b"IDAT", zlib.compress(bytes(pixels), 9))
png += chunk(b"IEND", b"")

with open("packaging/xbuild.png", "wb") as handle:
    handle.write(png)
print("wrote packaging/xbuild.png", len(png), "bytes")
