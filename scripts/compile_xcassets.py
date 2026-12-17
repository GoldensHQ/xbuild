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

from coreui_car import blocks  # noqa: E402
from coreui_car import structs as S  # noqa: E402
from coreui_car.decode import gzip_compress  # noqa: E402
from coreui_car.writer import Appearance, BuildOptions, ImageRendition, builder_from_options  # noqa: E402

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

def _p3_to_srgb(r: float, g: float, b: float) -> tuple[int, int, int]:
    # Convert a display-p3 encoded colour to sRGB encoded bytes.
    def lin(x: float) -> float:
        return x / 12.92 if x <= 0.04045 else ((x + 0.055) / 1.055) ** 2.4

    def gam(x: float) -> float:
        return 12.92 * x if x <= 0.0031308 else 1.055 * (x ** (1 / 2.4)) - 0.055

    r, g, b = lin(r), lin(g), lin(b)
    x = 0.4865709 * r + 0.2656677 * g + 0.1982173 * b
    y = 0.2289746 * r + 0.6917385 * g + 0.0792869 * b
    z = 0.0 * r + 0.0451134 * g + 1.0439444 * b
    rr = 3.2404542 * x - 1.5371385 * y - 0.4985314 * z
    gg = -0.9692660 * x + 1.8760108 * y + 0.0415560 * z
    bb = 0.0556434 * x - 0.2040259 * y + 1.0572252 * z
    return (int(max(0.0, min(1.0, gam(rr))) * 255),
            int(max(0.0, min(1.0, gam(gg))) * 255),
            int(max(0.0, min(1.0, gam(bb))) * 255))


def color(text: str) -> tuple[int, int, int, int]:
    prefix = ""
    if ":" in text:
        prefix, text = text.split(":", 1)
    parts = [float(p) for p in text.split(",")]
    if prefix.startswith("display-p3"):
        r, g, b = _p3_to_srgb(parts[0], parts[1], parts[2])
    else:
        r, g, b = (int(max(0.0, min(1.0, p)) * 255) for p in parts[:3])
    a = int(max(0.0, min(1.0, parts[3] if len(parts) > 3 else 1.0)) * 255)
    return r, g, b, a


def _choose_specialization(entries: list, appearance: str) -> any:
    best = None
    best_score = -1
    for entry in entries:
        if not isinstance(entry, dict) or "value" not in entry:
            continue
        app = entry.get("appearance")
        idi = entry.get("idiom")
        if app is not None and app != appearance:
            continue
        if idi is not None and idi not in ("iOS", "square", "macOS", "watchOS"):
            continue
        # Prefer the target device's own idiom; fall back to square.
        if idi == "iOS":
            idi_score = 4
        elif idi == "square":
            idi_score = 2
        elif idi is None:
            idi_score = 1
        else:
            idi_score = 0
        if idi not in ("iOS", "square", None):
            continue
        app_score = 10 if app == appearance and app is not None else 0
        score = idi_score + app_score
        if score > best_score:
            best_score = score
            best = entry.get("value")
    return best


def _specialized(node: dict, key: str, appearance: str):
    if key in node:
        return node.get(key)
    spec_key = key + "-specializations"
    if isinstance(node.get(spec_key), list):
        return _choose_specialization(node[spec_key], appearance)
    return None


def _parse_fill(spec, appearance: str):
    if spec is None:
        return None
    if isinstance(spec, str):
        if spec == "none":
            return None
        return {"kind": "solid", "color": color(spec)}
    if not isinstance(spec, dict):
        return None
    if isinstance(spec.get("linear-gradient"), list):
        colors = [color(c) for c in spec["linear-gradient"]]
        orientation = spec.get("orientation") or {
            "start": {"x": 0.5, "y": 0.0},
            "stop": {"x": 0.5, "y": 1.0},
        }
        return {"kind": "linear", "colors": colors, "orientation": orientation}
    if "automatic-gradient" in spec:
        return {"kind": "automatic", "color": color(spec["automatic-gradient"])}
    solid = spec.get("solid") or spec.get("color")
    if isinstance(solid, str):
        return {"kind": "solid", "color": color(solid)}
    return None


def _fill_pixel(fill: dict, x: int, y: int, size: int) -> tuple[int, int, int, int]:
    if fill is None:
        return (0, 0, 0, 0)
    if fill["kind"] == "solid":
        return fill["color"]
    if fill["kind"] == "automatic":
        r, g, b, a = fill["color"]
        # A gentle top-to-bottom shade, matching Icon Composer's glass look.
        t = y / max(1, size - 1)
        factor = 1.0 - 0.12 * t
        return (int(r * factor), int(g * factor), int(b * factor), a)
    if fill["kind"] == "linear":
        colors = fill["colors"]
        orientation = fill["orientation"]
        start = orientation["start"]
        stop = orientation["stop"]
        vx = stop["x"] - start["x"]
        vy = stop["y"] - start["y"]
        den = vx * vx + vy * vy
        if den <= 0:
            t = 0.0
        else:
            t = ((x / size - start["x"]) * vx + (y / size - start["y"]) * vy) / den
        t = max(0.0, min(1.0, t))
        if len(colors) == 1:
            return colors[0]
        f = t * (len(colors) - 1)
        i = int(f)
        f -= i
        c0 = colors[i]
        c1 = colors[min(i + 1, len(colors) - 1)]
        return tuple(round(c0[k] + (c1[k] - c0[k]) * f) for k in range(4))
    return (0, 0, 0, 0)


def _rounded_rect_alpha(x: float, y: float, cx: float, cy: float,
                        half: float, radius: float) -> float:
    dx = max(abs(x - cx) - (half - radius), 0.0)
    dy = max(abs(y - cy) - (half - radius), 0.0)
    dist = math.hypot(dx, dy)
    if dist <= radius - 0.5:
        return 1.0
    if dist >= radius + 0.5:
        return 0.0
    return radius + 0.5 - dist


def render_icon(path: str, appearance: str) -> bytearray:
    import math

    icon_path = os.path.join(path, "icon.json")
    icon = json.load(open(icon_path))
    size = 1024
    _image_cache = {}

    def load_image(name: str):
        if name in _image_cache:
            return _image_cache[name]
        full = os.path.join(path, "Assets", name)
        if not os.path.exists(full):
            return None
        w, h, rgba = read_png(full)
        # alpha bounding box
        minx, miny = w, h
        maxx, maxy = -1, -1
        for yy in range(h):
            row = yy * w * 4
            for xx in range(w):
                if rgba[row + xx * 4 + 3] > 0:
                    minx = min(minx, xx)
                    maxx = max(maxx, xx)
                    miny = min(miny, yy)
                    maxy = max(maxy, yy)
        if maxx < 0:
            minx = miny = 0
            maxx = w - 1
            maxy = h - 1
        _image_cache[name] = (w, h, rgba, (minx, miny, maxx, maxy))
        return _image_cache[name]

    # Root fill. In dark appearance, an automatic gradient without an explicit
    # dark specialization becomes the system's neutral grey gradient.
    root_fill_spec = icon.get("fill")
    root_dark_spec = None
    if isinstance(icon.get("fill-specializations"), list):
        root_dark_spec = _choose_specialization(
            icon["fill-specializations"], "dark")
    if appearance == "dark" and root_dark_spec is not None:
        root_fill = _parse_fill(root_dark_spec, appearance)
    elif appearance == "dark" and isinstance(root_fill_spec, dict) \
            and "automatic-gradient" in root_fill_spec \
            and not isinstance(icon.get("fill-specializations"), list):
        root_fill = None  # replaced below
    else:
        root_fill = _parse_fill(root_fill_spec, appearance)

    base = bytearray(size * size * 4)
    if appearance == "dark" and root_fill is None \
            and isinstance(root_fill_spec, dict) \
            and "automatic-gradient" in root_fill_spec:
        for y in range(size):
            t = y / max(1, size - 1)
            v = int(49 * (1 - t) + 20 * t)
            row = y * size * 4
            for x in range(size):
                o = row + x * 4
                base[o:o + 4] = bytes((v, v, v, 255))
    else:
        for y in range(size):
            row = y * size * 4
            for x in range(size):
                r, g, b, a = _fill_pixel(root_fill, x, y, size)
                base[row + x * 4:row + x * 4 + 4] = bytes((r, g, b, a))

    def composite_layer(layer, group_scale, group_tx, group_ty):
        nonlocal base
        if _specialized(layer, "hidden", appearance) is True:
            return
        layer_scale = 1.0
        layer_tx = 0.0
        layer_ty = 0.0
        pos = _specialized(layer, "position", appearance)
        if isinstance(pos, dict):
            layer_scale = float(pos.get("scale", 1.0))
            translation = pos.get("translation-in-points")
            if isinstance(translation, (list, tuple)) and len(translation) == 2:
                layer_tx = float(translation[0])
                layer_ty = float(translation[1])
        total_scale = group_scale * layer_scale
        if total_scale <= 0:
            total_scale = 1.0
        total_tx = group_tx + layer_tx * group_scale
        total_ty = group_ty + layer_ty * group_scale

        opacity = _specialized(layer, "opacity", appearance)
        if opacity is None:
            opacity = layer.get("opacity")
        if opacity is None:
            opacity = 1.0
        opacity = float(opacity)

        fill_spec = _specialized(layer, "fill", appearance)
        fill = _parse_fill(fill_spec, appearance)

        name = layer.get("image-name")
        image = load_image(name) if name else None

        if image is None and fill is None:
            return

        # Determine destination bounding box.
        if image is not None:
            w, h, rgba, bbox = image
            minx, miny, maxx, maxy = bbox
        else:
            minx, miny, maxx, maxy = 0, 0, size - 1, size - 1
        # Transform source bbox to destination.
        dx0 = int((minx - size / 2) * total_scale + size / 2 + total_tx)
        dy0 = int((miny - size / 2) * total_scale + size / 2 + total_ty)
        dx1 = int((maxx + 1 - size / 2) * total_scale + size / 2 + total_tx)
        dy1 = int((maxy + 1 - size / 2) * total_scale + size / 2 + total_ty)
        dx0 = max(0, dx0 - 2)
        dy0 = max(0, dy0 - 2)
        dx1 = min(size, dx1 + 2)
        dy1 = min(size, dy1 + 2)

        inv = 1.0 / total_scale
        for y in range(dy0, dy1):
            sy = (y + 0.5 - size / 2 - total_ty) * inv + size / 2 - 0.5
            y0 = int(math.floor(sy))
            if y0 < 0:
                y0 = 0
            y1 = min(h - 1 if image is not None else size - 1, y0 + 1)
            fy = sy - y0
            if fy < 0:
                fy = 0.0
            if y0 >= (h if image is not None else size):
                continue
            for x in range(dx0, dx1):
                sx = (x + 0.5 - size / 2 - total_tx) * inv + size / 2 - 0.5
                x0 = int(math.floor(sx))
                if x0 < 0:
                    x0 = 0
                x1 = min((w if image is not None else size) - 1, x0 + 1)
                fx = sx - x0
                if fx < 0:
                    fx = 0.0
                if x0 >= (w if image is not None else size):
                    continue
                if image is not None:
                    def sample(cx, cy):
                        o = (cy * w + cx) * 4
                        return (rgba[o], rgba[o + 1], rgba[o + 2], rgba[o + 3])

                    s00 = sample(x0, y0)
                    s10 = sample(x1, y0)
                    s01 = sample(x0, y1)
                    s11 = sample(x1, y1)
                    src_r = (s00[0] * (1 - fx) + s10[0] * fx) * (1 - fy) + \
                            (s01[0] * (1 - fx) + s11[0] * fx) * fy
                    src_g = (s00[1] * (1 - fx) + s10[1] * fx) * (1 - fy) + \
                            (s01[1] * (1 - fx) + s11[1] * fx) * fy
                    src_b = (s00[2] * (1 - fx) + s10[2] * fx) * (1 - fy) + \
                            (s01[2] * (1 - fx) + s11[2] * fx) * fy
                    src_a = (s00[3] * (1 - fx) + s10[3] * fx) * (1 - fy) + \
                            (s01[3] * (1 - fx) + s11[3] * fx) * fy
                else:
                    src_r, src_g, src_b, src_a = 255, 255, 255, 255

                if fill is not None and image is not None:
                    fr, fg, fb, fa = _fill_pixel(fill, x, y, size)
                    # Use image alpha as mask.
                    src_r, src_g, src_b = fr, fg, fb
                    src_a = src_a * (fa / 255.0)
                elif fill is not None and image is None:
                    fr, fg, fb, fa = _fill_pixel(fill, x, y, size)
                    src_r, src_g, src_b, src_a = fr, fg, fb, fa

                src_a = max(0.0, min(255.0, src_a * opacity))
                if src_a <= 0:
                    continue
                sa = src_a / 255.0
                o = y * size * 4 + x * 4
                da = base[o + 3] / 255.0
                if da <= 0:
                    base[o:o + 4] = bytes((int(src_r), int(src_g), int(src_b), int(src_a)))
                    continue
                out_a = sa + da * (1 - sa)
                if out_a <= 0:
                    base[o:o + 4] = b"\x00\x00\x00\x00"
                    continue
                for c, val in enumerate((src_r, src_g, src_b)):
                    base[o + c] = int((val * sa + base[o + c] * da * (1 - sa)) / out_a)
                base[o + 3] = int(out_a * 255)

    # Groups are listed top-to-bottom; draw bottom-to-top.
    for group in reversed(icon.get("groups", [])):
        if _specialized(group, "hidden", appearance) is True:
            continue
        group_scale = 1.0
        group_tx = 0.0
        group_ty = 0.0
        gpos = _specialized(group, "position", appearance)
        if isinstance(gpos, dict):
            group_scale = float(gpos.get("scale", 1.0))
            translation = gpos.get("translation-in-points")
            if isinstance(translation, (list, tuple)) and len(translation) == 2:
                group_tx = float(translation[0])
                group_ty = float(translation[1])
        for layer in reversed(group.get("layers", [])):
            composite_layer(layer, group_scale, group_tx, group_ty)

    return base


def build_icon_car(appearances: dict, output: str, deployment: str) -> None:
    IOS_KEY_TOKENS = [7, 13, 12, 15, 16, 9, 8, 24, 21, 17, 1, 2]
    ELEMENT = 85
    PART_HOLDER = 218
    PART_CONTENT = 220
    IDENTIFIER = 0x4321
    MLEC_VERSION_LIGHT = 3
    MLEC_VERSION_DARK = 1
    KCBC_CHUNK_ROWS = 341

    def build_content_csi(name: str, pixels: bytes, width: int, version: int) -> bytes:
        csi = blocks.CSIHeader(
            version=1,
            flags=blocks.Flags(),
            width=width,
            height=width,
            scale_factor=100,
            encoding=b"BGRA",
            color_model=S.COLORMODEL_RGB,
            modification_time=0,
            layout_type=S.LayoutType.OnePartScale.value,
            name=name,
            tlv_length=0,
            bitmap_count=1,
            _bitmap_zero=0,
            rendition_length=0,
            tlvs=[
                blocks.TlvSlices([blocks.Slice(0, 0, width, width)]),
                blocks.TlvMetrics(
                    blocks.Metric(0, 0), blocks.Metric(0, 0),
                    blocks.Metric(width, width)),
                blocks.TlvBlendModeOpacity(0, 1.0),
                blocks.TlvEXIFOrientation(1),
                blocks.TlvBytesPerRow(width * 4),
            ],
            payload=None,
        )
        csi.payload = _mlec_payload(pixels, width, version)
        return blocks.build_csi_block(csi)

    def _mlec_payload(pixels: bytes, width: int, version: int) -> bytes:
        row_bytes = width * 4
        remaining = width
        chunks = []
        off = 0
        while remaining > 0:
            rows = min(KCBC_CHUNK_ROWS, remaining)
            chunks.append((rows, gzip_compress(pixels[off:off + rows * row_bytes])))
            off += rows * row_bytes
            remaining -= rows
        return blocks.build_theme_payload_multi(
            S.COMP_GZIP, chunks, version=version, tag=b"KCBC")

    def build_holder_csi() -> bytes:
        csi = blocks.CSIHeader(
            version=1,
            flags=blocks.Flags(),
            width=0,
            height=0,
            scale_factor=0,
            encoding=b"\x00\x00\x00\x00",
            color_model=0,
            modification_time=0,
            layout_type=S.LayoutType.MultisizeImage.value,
            name="AppIcon",
            tlv_length=0,
            bitmap_count=1,
            _bitmap_zero=0,
            rendition_length=0,
            tlvs=[blocks.TlvBlendModeOpacity(0, 0.0),
                  blocks.TlvEXIFOrientation(1)],
            payload=None,
        )
        csi.payload = b"SISM" + struct.pack("<2I", 1, 1) + \
            struct.pack("<2I2H", 1024, 1024, 1, 0)
        return blocks.build_csi_block(csi)

    def key_values(*, appearance: int, part: int, dimension2: int) -> list:
        values = {t: 0 for t in IOS_KEY_TOKENS}
        values.update({
            7: appearance,
            12: 1,
            15: 1,
            9: dimension2,
            17: IDENTIFIER,
            1: ELEMENT,
            2: part,
        })
        return [values[t] for t in IOS_KEY_TOKENS]

    opts = BuildOptions(
        deployment_platform="ios",
        deployment_platform_version=deployment,
        coreui_version=971,
        key_semantics=2,
        main_version_string="@(#)PROGRAM:CoreUI  PROJECT:CoreUI-971.6",
        version_string="Xcode 26.1.1 (17B100) via AssetCatalogSimulatorAgent",
        authoring_tool="@(#)PROGRAM:CoreThemeDefinition  PROJECT:CoreThemeDefinition-653.2  [IIO-2784.1.3.3]",
    )
    builder = builder_from_options(opts, key_tokens=IOS_KEY_TOKENS)
    builder.add_appearance(Appearance("UIAppearanceAny", b"\x00\x00"))
    builder.add_appearance(Appearance("UIAppearanceDark", b"\x01\x00"))
    builder.add_appearance(Appearance("ISAppearanceTintable", b"\x0a\x00"))

    builder.add_raw_facet(
        "AppIcon",
        blocks.build_facet_token(
            blocks.FacetToken(0, 0, [(1, ELEMENT), (2, PART_CONTENT),
                                     (17, IDENTIFIER)])))

    # Holder rendition (any appearance).
    builder.add_raw_rendition(
        blocks.encode_key_values(key_values(appearance=0, part=PART_HOLDER,
                                           dimension2=0)),
        build_holder_csi())

    # Light rendition.
    light = appearances.get(0)
    if light is not None:
        pixels = bytearray(len(light))
        for i in range(0, len(light), 4):
            r, g, b, a = light[i:i + 4]
            pixels[i:i + 4] = bytes((b, g, r, a))
        builder.add_raw_rendition(
            blocks.encode_key_values(key_values(appearance=0, part=PART_CONTENT,
                                               dimension2=1)),
            build_content_csi("AppIcon_1024.png", bytes(pixels), 1024,
                             MLEC_VERSION_LIGHT))

    # Dark rendition.
    dark = appearances.get(1)
    if dark is not None:
        pixels = bytearray(len(dark))
        for i in range(0, len(dark), 4):
            r, g, b, a = dark[i:i + 4]
            pixels[i:i + 4] = bytes((b, g, r, a))
        builder.add_raw_rendition(
            blocks.encode_key_values(key_values(appearance=1, part=PART_CONTENT,
                                               dimension2=1)),
            build_content_csi("AppIcon_1024_dark.png", bytes(pixels), 1024,
                             MLEC_VERSION_DARK))

    os.makedirs(output, exist_ok=True)
    with open(os.path.join(output, "Assets.car"), "wb") as fh:
        fh.write(builder.build())


def icon_image(path: str) -> tuple[int, int, bytearray]:
    light = render_icon(path, "light")
    return 1024, 1024, light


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
        light = render_icon(args.catalog, "light")
        dark = render_icon(args.catalog, "dark")
        os.makedirs(args.output, exist_ok=True)
        build_icon_car({0: light, 1: dark}, args.output, args.deployment_target)
        write_loose(light, 1024, args.output)
        update_plist(args.info_plist)
        print(f"compiled {args.catalog} -> {os.path.join(args.output, 'Assets.car')}")
        return 0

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
