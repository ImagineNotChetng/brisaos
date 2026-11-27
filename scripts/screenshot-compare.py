#!/usr/bin/env python3
"""Lossless PPM/PNG image loader, PNG writer, and tolerance-based screenshot comparator.

Uses only the Python 3 standard library (no Pillow/ImageMagick dependency) so CI and
developer environments can compare QEMU screendumps against committed PNG references.
"""

import argparse
import os
import struct
import sys
import zlib


PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


def _paeth_predictor(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa = abs(p - a)
    pb = abs(p - b)
    pc = abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def load_ppm(data: bytes) -> tuple[int, int, bytes]:
    """Parses binary P6 or ASCII P3 PPM (maxval 255) into (width, height, rgb_bytes)."""
    n = len(data)
    idx = 0
    tokens = []
    while len(tokens) < 4:
        while idx < n and data[idx] in (9, 10, 11, 12, 13, 32):
            idx += 1
        if idx >= n:
            raise ValueError("truncated PPM header")
        if data[idx] == ord("#"):
            nl = data.find(b"\n", idx)
            if nl < 0:
                raise ValueError("unterminated comment in PPM header")
            idx = nl + 1
            continue
        start = idx
        while idx < n and data[idx] not in (9, 10, 11, 12, 13, 32, ord("#")):
            idx += 1
        tokens.append(data[start:idx])

    magic = tokens[0]
    w, h, maxv = int(tokens[1]), int(tokens[2]), int(tokens[3])
    if w <= 0 or h <= 0 or maxv != 255:
        raise ValueError(f"unsupported PPM header: {magic!r} {w}x{h} maxval={maxv}")

    expected_len = w * h * 3
    if magic == b"P6":
        if idx >= n or data[idx] not in (9, 10, 11, 12, 13, 32):
            raise ValueError("missing whitespace separator after P6 maxval")
        idx += 1
        payload = data[idx:]
        if len(payload) < expected_len:
            raise ValueError(f"truncated P6 payload: expected {expected_len}, got {len(payload)}")
        return w, h, payload[:expected_len]

    if magic == b"P3":
        # Strip comments from ASCII body before parsing integer tokens.
        cleaned_lines = []
        for line in data[idx:].splitlines():
            hash_pos = line.find(b"#")
            if hash_pos >= 0:
                line = line[:hash_pos]
            cleaned_lines.append(line)
        vals = b" ".join(cleaned_lines).split()
        if len(vals) < expected_len:
            raise ValueError(f"truncated P3 payload: expected {expected_len}, got {len(vals)}")
        rgb = bytes(int(v) for v in vals[:expected_len])
        return w, h, rgb

    raise ValueError(f"unsupported PPM magic: {magic!r}")


def load_png(data: bytes) -> tuple[int, int, bytes]:
    """Decodes an 8-bit non-interlaced RGB or RGBA PNG into (width, height, rgb_bytes)."""
    if len(data) < 8 or data[:8] != PNG_SIGNATURE:
        raise ValueError("invalid PNG signature")

    idx = 8
    w = h = bit_depth = color_type = interlace = -1
    idat_parts = []

    while idx + 8 <= len(data):
        chunk_len, chunk_type = struct.unpack(">I4s", data[idx : idx + 8])
        idx += 8
        if idx + chunk_len + 4 > len(data):
            raise ValueError(f"truncated PNG chunk {chunk_type!r}")
        chunk_data = data[idx : idx + chunk_len]
        chunk_crc = struct.unpack(">I", data[idx + chunk_len : idx + chunk_len + 4])[0]
        idx += chunk_len + 4

        calc_crc = zlib.crc32(chunk_type)
        calc_crc = zlib.crc32(chunk_data, calc_crc) & 0xFFFFFFFF
        if calc_crc != chunk_crc:
            raise ValueError(f"CRC mismatch in PNG chunk {chunk_type!r}")

        if chunk_type == b"IHDR":
            if chunk_len != 13:
                raise ValueError("invalid IHDR length")
            w, h, bit_depth, color_type, comp, filt, interlace = struct.unpack(">IIBBBBB", chunk_data)
            if comp != 0 or filt != 0:
                raise ValueError(f"unsupported PNG compression/filter: {comp}/{filt}")
        elif chunk_type == b"IDAT":
            idat_parts.append(chunk_data)
        elif chunk_type == b"IEND":
            break

    if w <= 0 or h <= 0:
        raise ValueError("missing or invalid IHDR")
    if bit_depth != 8 or color_type not in (2, 6) or interlace != 0:
        raise ValueError(
            f"unsupported PNG format: depth={bit_depth} color={color_type} interlace={interlace}"
        )

    bpp = 3 if color_type == 2 else 4
    stride = w * bpp
    raw = zlib.decompress(b"".join(idat_parts))
    if len(raw) != h * (stride + 1):
        raise ValueError(f"unexpected decompressed PNG size: {len(raw)} vs {h * (stride + 1)}")

    prev_row = bytearray(stride)
    out = bytearray(w * h * 3)
    src_pos = 0

    for y in range(h):
        ftype = raw[src_pos]
        src_pos += 1
        scan = raw[src_pos : src_pos + stride]
        src_pos += stride

        if ftype == 0:
            cur = bytearray(scan)
        elif ftype == 1:
            cur = bytearray(stride)
            for i in range(stride):
                left = cur[i - bpp] if i >= bpp else 0
                cur[i] = (scan[i] + left) & 0xFF
        elif ftype == 2:
            cur = bytearray(stride)
            for i in range(stride):
                cur[i] = (scan[i] + prev_row[i]) & 0xFF
        elif ftype == 3:
            cur = bytearray(stride)
            for i in range(stride):
                left = cur[i - bpp] if i >= bpp else 0
                cur[i] = (scan[i] + ((left + prev_row[i]) >> 1)) & 0xFF
        elif ftype == 4:
            cur = bytearray(stride)
            for i in range(stride):
                a = cur[i - bpp] if i >= bpp else 0
                b = prev_row[i]
                c = prev_row[i - bpp] if i >= bpp else 0
                cur[i] = (scan[i] + _paeth_predictor(a, b, c)) & 0xFF
        else:
            raise ValueError(f"invalid PNG scanline filter type: {ftype}")

        dst_row_off = y * w * 3
        if bpp == 3:
            out[dst_row_off : dst_row_off + stride] = cur
        else:
            for x in range(w):
                si = x * 4
                di = dst_row_off + x * 3
                out[di] = cur[si]
                out[di + 1] = cur[si + 1]
                out[di + 2] = cur[si + 2]
        prev_row = cur

    return w, h, bytes(out)


def load_image(path: str) -> tuple[int, int, bytes]:
    """Loads a PNG, P6 PPM, or P3 PPM image into (width, height, rgb_bytes)."""
    with open(path, "rb") as f:
        data = f.read()
    if data.startswith(PNG_SIGNATURE):
        return load_png(data)
    if data.startswith((b"P6", b"P3")):
        return load_ppm(data)
    raise ValueError(f"unrecognized image format in {path}")


def _png_chunk(chunk_type: bytes, payload: bytes) -> bytes:
    crc = zlib.crc32(chunk_type)
    crc = zlib.crc32(payload, crc) & 0xFFFFFFFF
    return struct.pack(">I", len(payload)) + chunk_type + payload + struct.pack(">I", crc)


def save_png(path: str, width: int, height: int, rgb: bytes) -> None:
    """Writes an 8-bit lossless RGB PNG using stdlib zlib."""
    if len(rgb) != width * height * 3:
        raise ValueError("RGB buffer length mismatch")
    parent = os.path.dirname(path)
    if parent:
        os.makedirs(parent, exist_ok=True)

    stride = width * 3
    raw = bytearray((stride + 1) * height)
    dst = 0
    for y in range(height):
        raw[dst] = 0  # Filter type 0 (None): fast and compresses cleanly with zlib level 9
        dst += 1
        src = y * stride
        raw[dst : dst + stride] = rgb[src : src + stride]
        dst += stride

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    idat = zlib.compress(bytes(raw), level=9)
    png_bytes = PNG_SIGNATURE + _png_chunk(b"IHDR", ihdr) + _png_chunk(b"IDAT", idat) + _png_chunk(b"IEND", b"")

    tmp_path = f"{path}.tmp.{os.getpid()}"
    with open(tmp_path, "wb") as f:
        f.write(png_bytes)
    os.replace(tmp_path, path)


def compare_images(
    w1: int,
    h1: int,
    actual: bytes,
    w2: int,
    h2: int,
    ref: bytes,
    channel_tol: int,
    max_diff_pct: float,
) -> dict:
    """Compares two RGB buffers and returns structured metrics + optional diff buffer."""
    if (w1, h1) != (w2, h2):
        return {
            "passed": False,
            "reason": f"dimension mismatch: actual {w1}x{h1} != reference {w2}x{h2}",
            "width": w1,
            "height": h1,
            "diff_pixels": w1 * h1,
            "total_pixels": w1 * h1,
            "diff_pct": 100.0,
            "max_ch_diff": 255,
            "mean_abs_err": 255.0,
            "first_diff": None,
            "bbox": None,
            "diff_rgb": None,
        }

    total_pixels = w1 * h1
    if actual == ref:
        return {
            "passed": True,
            "reason": "exact match",
            "width": w1,
            "height": h1,
            "diff_pixels": 0,
            "total_pixels": total_pixels,
            "diff_pct": 0.0,
            "max_ch_diff": 0,
            "mean_abs_err": 0.0,
            "first_diff": None,
            "bbox": None,
            "diff_rgb": None,
        }

    stride = w1 * 3
    diff_pixels = 0
    max_ch_diff = 0
    total_abs_err = 0
    first_diff = None
    min_x, min_y = w1, h1
    max_x, max_y = -1, -1

    for y in range(h1):
        row_off = y * stride
        row_a = actual[row_off : row_off + stride]
        row_r = ref[row_off : row_off + stride]
        if row_a == row_r:
            continue
        for x in range(w1):
            px = x * 3
            ar, ag, ab = row_a[px], row_a[px + 1], row_a[px + 2]
            rr, rg, rb = row_r[px], row_r[px + 1], row_r[px + 2]
            dr = abs(ar - rr)
            dg = abs(ag - rg)
            db = abs(ab - rb)
            total_abs_err += dr + dg + db
            md = dr if dr >= dg else dg
            if db > md:
                md = db
            if md > max_ch_diff:
                max_ch_diff = md
            if md > channel_tol:
                diff_pixels += 1
                if first_diff is None:
                    first_diff = (x, y, (ar, ag, ab), (rr, rg, rb))
                if x < min_x:
                    min_x = x
                if x > max_x:
                    max_x = x
                if y < min_y:
                    min_y = y
                if y > max_y:
                    max_y = y

    diff_pct = (diff_pixels * 100.0) / total_pixels
    mean_abs_err = total_abs_err / (total_pixels * 3.0)
    passed = diff_pct <= max_diff_pct
    bbox = (min_x, min_y, max_x, max_y) if max_x >= 0 else None

    diff_rgb = None
    if not passed:
        diff_buf = bytearray(total_pixels * 3)
        for y in range(h1):
            row_off = y * stride
            for x in range(w1):
                i = row_off + x * 3
                ar, ag, ab = actual[i], actual[i + 1], actual[i + 2]
                rr, rg, rb = ref[i], ref[i + 1], ref[i + 2]
                md = max(abs(ar - rr), abs(ag - rg), abs(ab - rb))
                if md > channel_tol:
                    # Bright magenta/red highlight scaled by error magnitude.
                    diff_buf[i] = 255
                    diff_buf[i + 1] = 32 if md > 32 else 0
                    diff_buf[i + 2] = 64 if md > 32 else 220
                else:
                    # Dimmed actual pixel preserves spatial layout context.
                    diff_buf[i] = ar // 3
                    diff_buf[i + 1] = ag // 3
                    diff_buf[i + 2] = ab // 3
        diff_rgb = bytes(diff_buf)

    reason = (
        "within tolerance"
        if passed
        else f"{diff_pixels}/{total_pixels} pixels ({diff_pct:.4f}%) exceed channel_tol={channel_tol} (limit {max_diff_pct:.4f}%)"
    )
    return {
        "passed": passed,
        "reason": reason,
        "width": w1,
        "height": h1,
        "diff_pixels": diff_pixels,
        "total_pixels": total_pixels,
        "diff_pct": diff_pct,
        "max_ch_diff": max_ch_diff,
        "mean_abs_err": mean_abs_err,
        "first_diff": first_diff,
        "bbox": bbox,
        "diff_rgb": diff_rgb,
    }


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(
        description="Compare a captured screenshot (PPM/PNG) against a reference PNG with tolerance."
    )
    parser.add_argument("actual", help="Path to captured screenshot (PPM P6/P3 or PNG)")
    parser.add_argument("reference", help="Path to reference PNG image")
    parser.add_argument("--name", default=None, help="Label printed in status output")
    parser.add_argument(
        "--channel-tol",
        type=int,
        default=2,
        help="Max allowed per-channel RGB delta (0..255, default: 2)",
    )
    parser.add_argument(
        "--max-diff-pct",
        type=float,
        default=0.1,
        help="Max allowed percentage of pixels exceeding --channel-tol (default: 0.1)",
    )
    parser.add_argument("--actual-out", default=None, help="Write actual PNG here on failure")
    parser.add_argument("--diff-out", default=None, help="Write highlighted diff PNG here on failure")
    parser.add_argument(
        "--update",
        action="store_true",
        help="Save actual image as the lossless PNG reference and exit 0",
    )
    args = parser.parse_args(argv)

    if args.channel_tol < 0 or args.channel_tol > 255:
        print(f"[ERR] --channel-tol must be in 0..255, got {args.channel_tol}", file=sys.stderr)
        return 2
    if args.max_diff_pct < 0.0 or args.max_diff_pct > 100.0:
        print(f"[ERR] --max-diff-pct must be in 0..100, got {args.max_diff_pct}", file=sys.stderr)
        return 2

    label = args.name or os.path.splitext(os.path.basename(args.reference))[0]

    try:
        w1, h1, actual_rgb = load_image(args.actual)
    except Exception as exc:
        print(f"[FAIL] {label}: could not load actual image '{args.actual}': {exc}", file=sys.stderr)
        return 1

    if args.update:
        save_png(args.reference, w1, h1, actual_rgb)
        size_kb = os.path.getsize(args.reference) / 1024.0
        print(f"[UPDATED] {label}: wrote {args.reference} ({w1}x{h1}, {size_kb:.1f} KiB)")
        return 0

    if not os.path.exists(args.reference):
        if args.actual_out:
            save_png(args.actual_out, w1, h1, actual_rgb)
        print(
            f"[FAIL] {label}: missing reference image '{args.reference}' "
            "(run 'make update-screenshots' to record references)",
            file=sys.stderr,
        )
        return 1

    try:
        w2, h2, ref_rgb = load_image(args.reference)
    except Exception as exc:
        print(f"[FAIL] {label}: could not load reference '{args.reference}': {exc}", file=sys.stderr)
        return 1

    res = compare_images(w1, h1, actual_rgb, w2, h2, ref_rgb, args.channel_tol, args.max_diff_pct)
    if res["passed"]:
        # Remove any stale failure artifacts from previous runs.
        for p in (args.actual_out, args.diff_out):
            if p and os.path.exists(p):
                os.remove(p)
        print(
            f"[PASS] screenshot '{label}': {w1}x{h1} "
            f"(diff={res['diff_pixels']}/{res['total_pixels']} [{res['diff_pct']:.3f}% <= {args.max_diff_pct:.3f}%], "
            f"max_ch={res['max_ch_diff']} [tol={args.channel_tol}], mae={res['mean_abs_err']:.3f})"
        )
        return 0

    if args.actual_out:
        save_png(args.actual_out, w1, h1, actual_rgb)
    if args.diff_out and res["diff_rgb"] is not None:
        save_png(args.diff_out, w1, h1, res["diff_rgb"])

    details = res["reason"]
    if res["first_diff"] is not None:
        fx, fy, act_c, ref_c = res["first_diff"]
        details += f"; first diff at ({fx},{fy}) actual={act_c} ref={ref_c}"
    if res["bbox"] is not None:
        bx0, by0, bx1, by1 = res["bbox"]
        details += f"; bbox=({bx0},{by0})..({bx1},{by1})"
    print(f"[FAIL] screenshot '{label}': {details}", file=sys.stderr)
    if args.actual_out:
        print(f"       actual saved: {args.actual_out}", file=sys.stderr)
    if args.diff_out and res["diff_rgb"] is not None:
        print(f"       diff saved:   {args.diff_out}", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
