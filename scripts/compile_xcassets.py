#!/usr/bin/env python3
"""Compile an app icon into Assets.car without Xcode.

Reads either an Icon Composer document (``Foo.icon``) or an asset catalog's
``AppIcon.appiconset``, composites/decodes the source artwork with the Python
standard library, and writes a CoreUI catalog using the vendored
``GoldensHQ/coreui-car`` writer. Loose home-screen PNGs and the matching
Info.plist keys are emitted next to the catalog.
"""

from __future__ import annotations

import argparse
import json
import os
import plistlib
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "vendor", "coreui-car"))

from coreui_car import structs as S  # noqa: E402
from coreui_car.writer import BuildOptions, ImageRendition, builder_from_options  # noqa: E402

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


# --------------------------------------------------------------------------
# PNG (8-bit, non-interlaced)
# --------------------------------------------------------------------------

def _paeth(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def read_png(path: str) -> tuple[int, int, bytearray]:
    data = open(path, "rb").read()
    if not data.startswith(PNG_SIGNATURE):
        raise ValueError(f"not a PNG: {path}")
    pos = 8
    width = height = bit_depth = color_type = interlace = 0
    palette = b""
    trns = b""
    compressed = bytearray()
    while pos + 8 <= len(data):
        length = struct.unpack(">I", data[pos:pos + 4])[0]
        kind = data[pos + 4:pos + 8]
        payload = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if kind == b"IHDR":
            width, height, bit_depth, color_type, _, _, interlace = struct.unpack(
                ">IIBBBBB", payload)
        elif kind == b"PLTE":
            palette = payload
        elif kind == b"tRNS":
            trns = payload
        elif kind == b"IDAT":
            compressed += payload
        elif kind == b"IEND":
            break
    if bit_depth != 8 or interlace != 0:
        raise ValueError(f"unsupported PNG (depth {bit_depth}, interlace {interlace}): {path}")
    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}.get(color_type)
    if channels is None:
        raise ValueError(f"unsupported PNG color type {color_type}: {path}")

    raw = zlib.decompress(bytes(compressed))
    stride = width * channels
    rows = []
    prev = bytearray(stride)
    at = 0
    for _ in range(height):
        if at >= len(raw):
            break
        filt = raw[at]
        at += 1
        line = bytearray(raw[at:at + stride])
        at += stride
        if filt == 1:
            for i in range(channels, stride):
                line[i] = (line[i] + line[i - channels]) & 0xFF
        elif filt == 2:
            for i in range(stride):
                line[i] = (line[i] + prev[i]) & 0xFF
        elif filt == 3:
            for i in range(stride):
                left = line[i - channels] if i >= channels else 0
                line[i] = (line[i] + ((left + prev[i]) >> 1)) & 0xFF
        elif filt == 4:
            for i in range(stride):
                left = line[i - channels] if i >= channels else 0
                up_left = prev[i - channels] if i >= channels else 0
                line[i] = (line[i] + _paeth(left, prev[i], up_left)) & 0xFF
        elif filt != 0:
            raise ValueError(f"bad PNG filter {filt}: {path}")
        rows.append(line)
        prev = line

    out = bytearray(width * height * 4)
    for y, line in enumerate(rows):
        for x in range(width):
            o = (y * width + x) * 4
            if color_type == 0:
                v = line[x]
                out[o:o + 4] = bytes((v, v, v, 255))
            elif color_type == 2:
                r, g, b = line[x * 3:x * 3 + 3]
                out[o:o + 4] = bytes((r, g, b, 255))
            elif color_type == 3:
                index = line[x]
                r, g, b = palette[index * 3:index * 3 + 3]
                a = trns[index] if index < len(trns) else 255
                out[o:o + 4] = bytes((r, g, b, a))
            elif color_type == 4:
                v, a = line[x * 2:x * 2 + 2]
                out[o:o + 4] = bytes((v, v, v, a))
            else:
                out[o:o + 4] = line[x * 4:x * 4 + 4]
    return width, height, out


def write_png(path: str, width: int, height: int, rgba: bytes) -> None:
    raw = bytearray()
    stride = width * 4
    for y in range(height):
        raw.append(0)
        raw += rgba[y * stride:(y + 1) * stride]

    def chunk(kind: bytes, payload: bytes) -> bytes:
        return (struct.pack(">I", len(payload)) + kind + payload +
                struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF))

    png = PNG_SIGNATURE
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    png += chunk(b"IEND", b"")
    with open(path, "wb") as fh:
        fh.write(png)


def resize(width: int, height: int, rgba: bytes, out_w: int, out_h: int) -> bytearray:
    if width == out_w and height == out_h:
        return bytearray(rgba)
    out = bytearray(out_w * out_h * 4)
    for y in range(out_h):
        sy = (y + 0.5) * height / out_h - 0.5
        y0 = max(0, min(height - 1, int(sy)))
        y1 = min(height - 1, y0 + 1)
        fy = sy - y0
        for x in range(out_w):
            sx = (x + 0.5) * width / out_w - 0.5
            x0 = max(0, min(width - 1, int(sx)))
            x1 = min(width - 1, x0 + 1)
            fx = sx - x0
            i00 = (y0 * width + x0) * 4
            i10 = (y0 * width + x1) * 4
            i01 = (y1 * width + x0) * 4
            i11 = (y1 * width + x1) * 4
            o = (y * out_w + x) * 4
            for c in range(4):
                top = rgba[i00 + c] * (1 - fx) + rgba[i10 + c] * fx
                bottom = rgba[i01 + c] * (1 - fx) + rgba[i11 + c] * fx
                out[o + c] = int(top * (1 - fy) + bottom * fy)
    return out


# --------------------------------------------------------------------------
# Icon Composer documents
# --------------------------------------------------------------------------

def color(text: str) -> tuple[int, int, int, int]:
    value = text.split(":")[-1]
    parts = [float(p) for p in value.split(",")]
    r, g, b = (int(max(0.0, min(1.0, p)) * 255) for p in parts[:3])
    a = int(max(0.0, min(1.0, parts[3] if len(parts) > 3 else 1.0)) * 255)
    return r, g, b, a


def icon_background(icon: dict, size: int) -> bytearray:
    fill = icon.get("fill") or {}
    gradient = fill.get("linear-gradient")
    if gradient:
        start = color(gradient[0])
        stop = color(gradient[-1])
        out = bytearray(size * size * 4)
        for y in range(size):
            t = y / max(1, size - 1)
            px = bytes(int(start[c] * (1 - t) + stop[c] * t) for c in range(4))
            out[y * size * 4:(y + 1) * size * 4] = px * size
        return out
    solid = fill.get("solid") or fill.get("color")
    if isinstance(solid, str):
        r, g, b, a = color(solid)
        return bytearray(bytes((r, g, b, a)) * (size * size))
    return bytearray(size * size * 4)


def blend(dst: bytearray, src: bytes, pixels: int) -> None:
    for i in range(pixels):
        o = i * 4
        sa = src[o + 3] / 255.0
        if sa <= 0:
            continue
        da = dst[o + 3] / 255.0
        out_a = sa + da * (1 - sa)
        if out_a <= 0:
            dst[o:o + 4] = b"\x00\x00\x00\x00"
            continue
        for c in range(3):
            dst[o + c] = int((src[o + c] * sa + dst[o + c] * da * (1 - sa)) / out_a)
        dst[o + 3] = int(out_a * 255)


def icon_image(path: str) -> tuple[int, int, bytearray]:
    icon_json = os.path.join(path, "icon.json")
    icon = json.load(open(icon_json))
    size = 1024
    base = icon_background(icon, size)
    for group in icon.get("groups", []):
        for layer in group.get("layers", []):
            name = layer.get("image-name")
            if not name:
                continue
            layer_path = os.path.join(path, "Assets", name)
            if not os.path.exists(layer_path):
                continue
            _, _, rgba = read_png(layer_path)
            blend(base, rgba, size * size)
    return size, size, base


def appiconset_image(catalog: str, app_icon: str) -> tuple[int, int, bytearray] | None:
    set_path = os.path.join(catalog, app_icon + ".appiconset")
    contents = os.path.join(set_path, "Contents.json")
    if not os.path.exists(contents):
        return None
    spec = json.load(open(contents))
    candidates = []
    for image in spec.get("images", []):
        name = image.get("filename")
        if not name:
            continue
        full = os.path.join(set_path, name)
        if os.path.exists(full):
            candidates.append(full)
    if not candidates:
        return None
    # Prefer an explicit 1024 marketing icon, otherwise the largest file.
    def score(p: str) -> tuple[int, int]:
        try:
            w, h, _ = read_png(p)
        except Exception:
            return (0, 0)
        return (1 if "1024" in os.path.basename(p) else 0, w * h)
    best = max(candidates, key=score)
    return read_png(best)


# --------------------------------------------------------------------------
# Catalog
# --------------------------------------------------------------------------

SIZES = [
    (20, 2), (20, 3),
    (29, 2), (29, 3),
    (40, 2), (40, 3),
    (60, 2), (60, 3),
    (76, 1), (76, 2),
    (83.5, 2),
    (1024, 1),
]

LOOSE = [
    ("AppIcon60x60@2x.png", 120),
    ("AppIcon60x60@3x.png", 180),
    ("AppIcon76x76@2x~ipad.png", 152),
    ("AppIcon83.5x83.5@2x~ipad.png", 167),
    ("AppIcon1024x1024.png", 1024),
]


def build_car(rgba: bytes, source_size: int, output: str, deployment: str) -> None:
    options = BuildOptions(
        deployment_platform="iphoneos",
        deployment_platform_version=deployment,
    )
    builder = builder_from_options(options)
    for index, (points, scale) in enumerate(SIZES):
        pixels = int(round(points * scale))
        if points >= 1024:
            pixels = 1024
        scaled = resize(source_size, source_size, rgba, pixels, pixels)
        bgra = bytearray(pixels * pixels * 4)
        for i in range(pixels * pixels):
            r, g, b, a = scaled[i * 4:i * 4 + 4]
            bgra[i * 4:i * 4 + 4] = bytes((b, g, r, a))
        name = f"AppIcon{points:g}x{points:g}@{scale}x.png"
        builder.add_image(ImageRendition(
            name=name,
            pixels=bytes(bgra),
            width=pixels,
            height=pixels,
            scale_factor=scale * 100,
            key_scale=scale,
            identifier=0x9800 + index,
            compression=S.COMP_GZIP,
        ), facet_name="AppIcon")
    with open(os.path.join(output, "Assets.car"), "wb") as fh:
        fh.write(builder.build())


def write_loose(rgba: bytes, source_size: int, output: str) -> None:
    for name, pixels in LOOSE:
        scaled = resize(source_size, source_size, rgba, pixels, pixels)
        write_png(os.path.join(output, name), pixels, pixels, bytes(scaled))


def update_plist(path: str) -> None:
    if not path or not os.path.exists(path):
        return
    with open(path, "rb") as fh:
        info = plistlib.load(fh)
    info["CFBundleIconName"] = "AppIcon"
    info["CFBundleIcons"] = {
        "CFBundlePrimaryIcon": {
            "CFBundleIconFiles": ["AppIcon60x60"],
            "CFBundleIconName": "AppIcon",
        }
    }
    info["CFBundleIcons~ipad"] = {
        "CFBundlePrimaryIcon": {
            "CFBundleIconFiles": ["AppIcon76x76", "AppIcon83.5x83.5"],
            "CFBundleIconName": "AppIcon",
        }
    }
    with open(path, "wb") as fh:
        plistlib.dump(info, fh, fmt=plistlib.FMT_XML, sort_keys=False)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--catalog", required=True)
    parser.add_argument("--output", required=True)
    parser.add_argument("--info-plist")
    parser.add_argument("--app-icon", default="AppIcon")
    parser.add_argument("--deployment-target", default="17.0")
    args = parser.parse_args()

    if args.catalog.endswith(".icon"):
        width, height, rgba = icon_image(args.catalog)
    else:
        found = appiconset_image(args.catalog, args.app_icon)
        if found is None:
            print(f"no {args.app_icon}.appiconset in {args.catalog}", file=sys.stderr)
            return 0
        width, height, rgba = found
        if width != height:
            print("app icon must be square", file=sys.stderr)
            return 1

    os.makedirs(args.output, exist_ok=True)
    build_car(rgba, width, args.output, args.deployment_target)
    write_loose(rgba, width, args.output)
    update_plist(args.info_plist)
    print(f"compiled {args.catalog} -> {os.path.join(args.output, 'Assets.car')}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
