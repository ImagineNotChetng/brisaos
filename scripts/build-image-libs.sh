#!/usr/bin/env bash
# Downloads pinned zlib, libpng, IJG libjpeg, plutovg, and plutosvg archives,
# verifies their SHA-256 checksums, and builds static libraries with musl-gcc
# into build/imagelibs/.
set -euo pipefail

ZLIB_VERSION="1.4"
ZLIB_SHA256="02dd159783677a749c04adbdd02b55b8a2bcc7e054f51b76b549199a916ad584"
ZLIB_URL="https://github.com/madler/zlib/releases/download/v${ZLIB_VERSION}/zlib-${ZLIB_VERSION}.tar.gz"

LIBPNG_VERSION="1.6.59"
LIBPNG_SHA256="2540302a1844ad2b2b501977abecfa850f265f97b78f065a712ab4074a89f5b5"
LIBPNG_URL="https://github.com/pnggroup/libpng/archive/refs/tags/v${LIBPNG_VERSION}.tar.gz"

JPEG_VERSION="9f"
JPEG_SHA256="04705c110cb2469caa79fb71fba3d7bf834914706e9641a4589485c1f832565b"
JPEG_URL="https://www.ijg.org/files/jpegsrc.v${JPEG_VERSION}.tar.gz"

PLUTOVG_VERSION="1.3.3"
PLUTOVG_SHA256="2b0d17a6e016f47b86f9c00e2cb82600041b1ea1f7d2a00c2d46ae542cbfed3c"
PLUTOVG_URL="https://github.com/sammycage/plutovg/archive/refs/tags/v${PLUTOVG_VERSION}.tar.gz"

PLUTOSVG_VERSION="0.0.8"
PLUTOSVG_SHA256="49d5cfe772d3aa10cd4879f2f6e189f5083c08e4c8ea01bf3d5b87c97dfca7d2"
PLUTOSVG_URL="https://github.com/sammycage/plutosvg/archive/refs/tags/v${PLUTOSVG_VERSION}.tar.gz"

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
OUT_DIR="$BUILD_DIR/imagelibs"
WORK_DIR="${IMAGELIBS_WORK_DIR:-$HOME/.cache/winlinux-imagelibs}"

if [ -f "$OUT_DIR/lib/libz.a" ] && [ -f "$OUT_DIR/lib/libpng.a" ] && \
   [ -f "$OUT_DIR/lib/libjpeg.a" ] && [ -f "$OUT_DIR/lib/libplutovg.a" ] && \
   [ -f "$OUT_DIR/lib/libplutosvg.a" ] && [ -f "$OUT_DIR/include/png.h" ] && \
   [ -f "$OUT_DIR/include/jpeglib.h" ] && [ -f "$OUT_DIR/include/plutosvg.h" ]; then
    exit 0
fi

bash "$PROJECT_ROOT/scripts/uapi-headers.sh"
mkdir -p "$WORK_DIR" "$BUILD_DIR"

download_and_verify() {
    local url="$1"
    local dest="$2"
    local sha256="$3"
    if [ ! -f "$dest" ]; then
        curl -fL --retry 3 -o "$dest.part" "$url"
        mv "$dest.part" "$dest"
    fi
    if ! echo "$sha256  $dest" | sha256sum -c --quiet; then
        rm -f "$dest"
        echo "[ERR] Checksum mismatch: deleted $dest." >&2
        exit 1
    fi
}

extract_dir() {
    local tar_path="$1"
    local dst="$2"
    if [ ! -d "$dst" ]; then
        rm -rf "$dst.tmp"
        mkdir "$dst.tmp"
        tar -xf "$tar_path" -C "$dst.tmp" --strip-components=1
        mv "$dst.tmp" "$dst"
    fi
}

echo "[1/6] Downloading and verifying image libraries..."
ZLIB_TAR="$WORK_DIR/zlib-${ZLIB_VERSION}.tar.gz"
LIBPNG_TAR="$WORK_DIR/libpng-${LIBPNG_VERSION}.tar.gz"
JPEG_TAR="$WORK_DIR/jpegsrc.v${JPEG_VERSION}.tar.gz"
PLUTOVG_TAR="$WORK_DIR/plutovg-${PLUTOVG_VERSION}.tar.gz"
PLUTOSVG_TAR="$WORK_DIR/plutosvg-${PLUTOSVG_VERSION}.tar.gz"

download_and_verify "$ZLIB_URL" "$ZLIB_TAR" "$ZLIB_SHA256"
download_and_verify "$LIBPNG_URL" "$LIBPNG_TAR" "$LIBPNG_SHA256"
download_and_verify "$JPEG_URL" "$JPEG_TAR" "$JPEG_SHA256"
download_and_verify "$PLUTOVG_URL" "$PLUTOVG_TAR" "$PLUTOVG_SHA256"
download_and_verify "$PLUTOSVG_URL" "$PLUTOSVG_TAR" "$PLUTOSVG_SHA256"

ZLIB_SRC="$WORK_DIR/zlib-${ZLIB_VERSION}"
LIBPNG_SRC="$WORK_DIR/libpng-${LIBPNG_VERSION}"
JPEG_SRC="$WORK_DIR/jpeg-${JPEG_VERSION}"
PLUTOVG_SRC="$WORK_DIR/plutovg-${PLUTOVG_VERSION}"
PLUTOSVG_SRC="$WORK_DIR/plutosvg-${PLUTOSVG_VERSION}"

extract_dir "$ZLIB_TAR" "$ZLIB_SRC"
extract_dir "$LIBPNG_TAR" "$LIBPNG_SRC"
extract_dir "$JPEG_TAR" "$JPEG_SRC"
extract_dir "$PLUTOVG_TAR" "$PLUTOVG_SRC"
extract_dir "$PLUTOSVG_TAR" "$PLUTOSVG_SRC"

OBJ_DIR="$WORK_DIR/obj"
rm -rf "$OUT_DIR" "$OBJ_DIR"
mkdir -p "$OUT_DIR/lib" "$OUT_DIR/include" "$OBJ_DIR"

CFLAGS_COMMON=(-O2 -ffunction-sections -fdata-sections)

echo "[2/6] Building static zlib ${ZLIB_VERSION}..."
Z_SRCS=(
    adler32.c compress.c crc32.c deflate.c gzclose.c gzlib.c gzread.c gzwrite.c
    infback.c inffast.c inflate.c inftrees.c trees.c uncompr.c zutil.c
)
Z_OBJS=()
for s in "${Z_SRCS[@]}"; do
    o="$OBJ_DIR/z_$(basename "$s" .c).o"
    musl-gcc "${CFLAGS_COMMON[@]}" -DZ_HAVE_UNISTD_H -I"$ZLIB_SRC" -c "$ZLIB_SRC/$s" -o "$o"
    Z_OBJS+=("$o")
done
ar rcs "$OUT_DIR/lib/libz.a" "${Z_OBJS[@]}"
cp "$ZLIB_SRC/zlib.h" "$ZLIB_SRC/zconf.h" "$OUT_DIR/include/"

echo "[3/6] Building static libpng ${LIBPNG_VERSION}..."
cp "$LIBPNG_SRC/scripts/pnglibconf.h.prebuilt" "$OUT_DIR/include/pnglibconf.h"
cp "$LIBPNG_SRC/png.h" "$LIBPNG_SRC/pngconf.h" "$OUT_DIR/include/"
PNG_SRCS=(
    png.c pngerror.c pngget.c pngmem.c pngpread.c pngread.c pngrio.c pngrtran.c
    pngrutil.c pngset.c pngtrans.c pngwio.c pngwrite.c pngwtran.c pngwutil.c
)
PNG_OBJS=()
for s in "${PNG_SRCS[@]}"; do
    o="$OBJ_DIR/png_$(basename "$s" .c).o"
    musl-gcc "${CFLAGS_COMMON[@]}" -DPNG_ARM_NEON_OPT=0 -DPNG_INTEL_SSE_OPT=0 \
        -I"$OUT_DIR/include" -I"$LIBPNG_SRC" -c "$LIBPNG_SRC/$s" -o "$o"
    PNG_OBJS+=("$o")
done
ar rcs "$OUT_DIR/lib/libpng.a" "${PNG_OBJS[@]}"

echo "[4/6] Building static IJG libjpeg ${JPEG_VERSION}..."
JPEG_BUILD="$OBJ_DIR/jpeg"
mkdir -p "$JPEG_BUILD"
(
    cd "$JPEG_BUILD"
    CC=musl-gcc CFLAGS="-O2 -ffunction-sections -fdata-sections" \
        "$JPEG_SRC/configure" --disable-shared --enable-static >/dev/null
    make -j"$(nproc)" libjpeg.la >/dev/null
)
cp "$JPEG_BUILD/.libs/libjpeg.a" "$OUT_DIR/lib/libjpeg.a"
cp "$JPEG_BUILD/jconfig.h" "$JPEG_SRC/jpeglib.h" "$JPEG_SRC/jmorecfg.h" \
   "$JPEG_SRC/jerror.h" "$OUT_DIR/include/"

echo "[5/6] Building static plutovg ${PLUTOVG_VERSION}..."
cp "$PLUTOVG_SRC/include/plutovg.h" "$OUT_DIR/include/"
PVG_SRCS=(
    plutovg-blend.c plutovg-canvas.c plutovg-font.c plutovg-ft-math.c
    plutovg-ft-raster.c plutovg-ft-stroker.c plutovg-matrix.c plutovg-paint.c
    plutovg-path.c plutovg-rasterize.c plutovg-surface.c
)
PVG_OBJS=()
for s in "${PVG_SRCS[@]}"; do
    o="$OBJ_DIR/$(basename "$s" .c).o"
    musl-gcc "${CFLAGS_COMMON[@]}" -DPLUTOVG_BUILD -DPLUTOVG_BUILD_STATIC \
        -isystem "$BUILD_DIR/uapi" -I"$PLUTOVG_SRC/include" -I"$PLUTOVG_SRC/source" \
        -c "$PLUTOVG_SRC/source/$s" -o "$o"
    PVG_OBJS+=("$o")
done
ar rcs "$OUT_DIR/lib/libplutovg.a" "${PVG_OBJS[@]}"

echo "[6/6] Building static plutosvg ${PLUTOSVG_VERSION}..."
cp "$PLUTOSVG_SRC/source/plutosvg.h" "$OUT_DIR/include/"
musl-gcc "${CFLAGS_COMMON[@]}" -DPLUTOSVG_BUILD -DPLUTOSVG_BUILD_STATIC \
    -DPLUTOVG_BUILD_STATIC -I"$OUT_DIR/include" -I"$PLUTOSVG_SRC/source" \
    -c "$PLUTOSVG_SRC/source/plutosvg.c" -o "$OBJ_DIR/plutosvg.o"
ar rcs "$OUT_DIR/lib/libplutosvg.a" "$OBJ_DIR/plutosvg.o"

echo "Done! Installed zlib, libpng, libjpeg, plutovg, and plutosvg into $OUT_DIR"
