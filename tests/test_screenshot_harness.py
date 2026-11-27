#!/usr/bin/env python3
"""Host unit tests for scripts/screenshot-compare.py (roadmap 7.12)."""

import importlib.util
import os
import struct
import subprocess
import sys
import tempfile
import zlib

sys.dont_write_bytecode = True

PROJECT_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
COMPARE_SCRIPT = os.path.join(PROJECT_ROOT, "scripts", "screenshot-compare.py")

spec = importlib.util.spec_from_file_location("screenshot_compare", COMPARE_SCRIPT)
sc = importlib.util.module_from_spec(spec)
assert spec.loader is not None
spec.loader.exec_module(sc)


def make_gradient_rgb(w: int, h: int) -> bytes:
    buf = bytearray(w * h * 3)
    for y in range(h):
        for x in range(w):
            i = (y * w + x) * 3
            buf[i] = (x * 7 + y * 3) & 0xFF
            buf[i + 1] = (x * 5 + y * 11) & 0xFF
            buf[i + 2] = (x * 13 + y * 2) & 0xFF
    return bytes(buf)


def encode_png_with_filters(w: int, h: int, rgb: bytes, rgba: bool = False) -> bytes:
    """Encodes a PNG cycling through all 5 PNG filter types (0..4) to test decoder coverage."""
    bpp = 4 if rgba else 3
    color_type = 6 if rgba else 2
    stride = w * bpp

    rows = []
    for y in range(h):
        row = bytearray(stride)
        for x in range(w):
            si = (y * w + x) * 3
            di = x * bpp
            row[di] = rgb[si]
            row[di + 1] = rgb[si + 1]
            row[di + 2] = rgb[si + 2]
            if rgba:
                row[di + 3] = 255
        rows.append(row)

    raw = bytearray()
    prev = bytearray(stride)
    for y, cur in enumerate(rows):
        ftype = y % 5
        raw.append(ftype)
        if ftype == 0:
            raw.extend(cur)
        elif ftype == 1:
            for i in range(stride):
                left = cur[i - bpp] if i >= bpp else 0
                raw.append((cur[i] - left) & 0xFF)
        elif ftype == 2:
            for i in range(stride):
                raw.append((cur[i] - prev[i]) & 0xFF)
        elif ftype == 3:
            for i in range(stride):
                left = cur[i - bpp] if i >= bpp else 0
                raw.append((cur[i] - ((left + prev[i]) >> 1)) & 0xFF)
        elif ftype == 4:
            for i in range(stride):
                a = cur[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                raw.append((cur[i] - sc._paeth_predictor(a, b, c)) & 0xFF)
        prev = cur

    ihdr = struct.pack(">IIBBBBB", w, h, 8, color_type, 0, 0, 0)
    idat = zlib.compress(bytes(raw), level=6)
    return sc.PNG_SIGNATURE + sc._png_chunk(b"IHDR", ihdr) + sc._png_chunk(b"IDAT", idat) + sc._png_chunk(b"IEND", b"")


def write_ppm_p6(path: str, w: int, h: int, rgb: bytes) -> None:
    with open(path, "wb") as f:
        f.write(f"P6\n# synthetic QEMU screendump\n{w} {h}\n255\n".encode("ascii"))
        f.write(rgb)


def write_ppm_p3(path: str, w: int, h: int, rgb: bytes) -> None:
    with open(path, "w", encoding="ascii") as f:
        f.write(f"P3\n# ascii reference\n{w} {h}\n255\n")
        for y in range(h):
            parts = []
            for x in range(w):
                i = (y * w + x) * 3
                parts.append(f"{rgb[i]} {rgb[i + 1]} {rgb[i + 2]}")
            f.write(" ".join(parts) + "\n")


def run_cli(*args: str) -> subprocess.CompletedProcess:
    return subprocess.run([sys.executable, COMPARE_SCRIPT, *args], capture_output=True, text=True)


def test_codecs_roundtrip() -> None:
    w, h = 23, 19
    rgb = make_gradient_rgb(w, h)
    with tempfile.TemporaryDirectory() as tmp:
        p6 = os.path.join(tmp, "a.ppm")
        p3 = os.path.join(tmp, "b.ppm")
        png_rgb = os.path.join(tmp, "c.png")
        png_rgba = os.path.join(tmp, "d.png")
        png_saved = os.path.join(tmp, "e.png")

        write_ppm_p6(p6, w, h, rgb)
        write_ppm_p3(p3, w, h, rgb)
        with open(png_rgb, "wb") as f:
            f.write(encode_png_with_filters(w, h, rgb, rgba=False))
        with open(png_rgba, "wb") as f:
            f.write(encode_png_with_filters(w, h, rgb, rgba=True))
        sc.save_png(png_saved, w, h, rgb)

        for path in (p6, p3, png_rgb, png_rgba, png_saved):
            lw, lh, lrgb = sc.load_image(path)
            assert (lw, lh) == (w, h), f"dimension mismatch for {path}"
            assert lrgb == rgb, f"pixel mismatch for {path}"
    print("[PASS] test_codecs_roundtrip (P6, P3, PNG RGB/RGBA filters 0..4)")


def test_tolerance_and_diff_output() -> None:
    w, h = 40, 25  # 1000 pixels
    ref_rgb = make_gradient_rgb(w, h)

    with tempfile.TemporaryDirectory() as tmp:
        ref_png = os.path.join(tmp, "ref.png")
        actual_ppm = os.path.join(tmp, "actual.ppm")
        actual_out = os.path.join(tmp, "out.actual.png")
        diff_out = os.path.join(tmp, "out.diff.png")

        # Record reference from P6 PPM via --update.
        write_ppm_p6(actual_ppm, w, h, ref_rgb)
        r = run_cli(actual_ppm, ref_png, "--update")
        assert r.returncode == 0, r.stderr
        assert os.path.isfile(ref_png)

        # 1. Exact match passes with zero tolerance.
        r = run_cli(actual_ppm, ref_png, "--channel-tol", "0", "--max-diff-pct", "0")
        assert r.returncode == 0, r.stderr
        assert "diff=0/1000" in r.stdout

        # 2. Uniform +/-2 channel jitter passes with --channel-tol 2, fails with --channel-tol 1.
        jitter = bytearray(ref_rgb)
        for i in range(0, len(jitter), 3):
            jitter[i] = jitter[i] + 2 if jitter[i] <= 253 else jitter[i] - 2
        write_ppm_p6(actual_ppm, w, h, bytes(jitter))
        r = run_cli(actual_ppm, ref_png, "--channel-tol", "2", "--max-diff-pct", "0.0")
        assert r.returncode == 0, r.stderr
        assert "max_ch=2" in r.stdout

        r = run_cli(actual_ppm, ref_png, "--channel-tol", "1", "--max-diff-pct", "0.0")
        assert r.returncode == 1

        # 3. 3 large outlier pixels out of 1000 (0.3%) pass at 0.5%, fail at 0.2% with diff PNG.
        outliers = bytearray(ref_rgb)
        for x in (5, 6, 7):
            off = (10 * w + x) * 3
            outliers[off] ^= 0xFF
            outliers[off + 1] ^= 0xFF
        write_ppm_p6(actual_ppm, w, h, bytes(outliers))
        r = run_cli(actual_ppm, ref_png, "--channel-tol", "2", "--max-diff-pct", "0.5")
        assert r.returncode == 0, r.stderr

        r = run_cli(
            actual_ppm,
            ref_png,
            "--channel-tol",
            "2",
            "--max-diff-pct",
            "0.2",
            "--actual-out",
            actual_out,
            "--diff-out",
            diff_out,
        )
        assert r.returncode == 1
        assert "3/1000 pixels" in r.stderr
        assert "bbox=(5,10)..(7,10)" in r.stderr
        assert os.path.isfile(actual_out) and os.path.isfile(diff_out)

        # Verify diff image highlights pixel (5,10) in bright red/magenta and dims matching (0,0).
        dw, dh, drgb = sc.load_image(diff_out)
        assert (dw, dh) == (w, h)
        hi = (10 * w + 5) * 3
        assert drgb[hi] == 255
        assert drgb[0] == outliers[0] // 3

        # 4. Subsequent passing run cleans up stale failure artifacts.
        write_ppm_p6(actual_ppm, w, h, ref_rgb)
        r = run_cli(
            actual_ppm,
            ref_png,
            "--actual-out",
            actual_out,
            "--diff-out",
            diff_out,
        )
        assert r.returncode == 0
        assert not os.path.exists(actual_out) and not os.path.exists(diff_out)

        # 5. Dimension mismatch fails cleanly and still saves actual image.
        small_ppm = os.path.join(tmp, "small.ppm")
        write_ppm_p6(small_ppm, 10, 10, make_gradient_rgb(10, 10))
        r = run_cli(small_ppm, ref_png, "--actual-out", actual_out, "--diff-out", diff_out)
        assert r.returncode == 1
        assert "dimension mismatch" in r.stderr
        assert os.path.isfile(actual_out)

    print("[PASS] test_tolerance_and_diff_output")


def main() -> int:
    test_codecs_roundtrip()
    test_tolerance_and_diff_output()
    print("All screenshot harness unit tests passed.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
