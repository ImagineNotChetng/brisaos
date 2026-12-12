#!/usr/bin/env bash
# Downloads GNU bash 5.3 and its official patches (ADR 0019), verifies their SHA-256
# checksums, applies BrisaOS patches from scripts/patches/bash-*.patch, and builds a
# static musl /bin/bash into build/bash/ together with its license text.
set -euo pipefail

BASH_VERSION_PIN="5.3"
BASH_SHA256="0d5cd86965f869a26cf64f4b71be7b96f90a3ba8b3d74e27e8e9d9d5550f31ba"
BASH_URL="https://ftp.gnu.org/gnu/bash/bash-${BASH_VERSION_PIN}.tar.gz"
# Official patches bash53-001..bash53-NNN; the checksum covers their concatenation in order.
BASH_PATCHES=20
BASH_PATCHES_SHA256="67aa3c11559c91dde818a8466a6a0b312de5f42b0c3f6b90cdd61ec4b7c8fd4d"
BASH_PATCH_URL="https://ftp.gnu.org/gnu/bash/bash-${BASH_VERSION_PIN}-patches"

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
OUT_DIR="$BUILD_DIR/bash"
WORK_DIR="${BASH_WORK_DIR:-$HOME/.cache/brisa-bash}"
TARBALL="$WORK_DIR/bash-${BASH_VERSION_PIN}.tar.gz"
PATCH_DIR="$WORK_DIR/patches-${BASH_VERSION_PIN}"
SRC_DIR="$WORK_DIR/bash-${BASH_VERSION_PIN}-p${BASH_PATCHES}"

if [ -x "$OUT_DIR/bash" ] && [ -f "$OUT_DIR/COPYING" ]; then
    exit 0
fi

mkdir -p "$WORK_DIR" "$PATCH_DIR" "$BUILD_DIR"

echo "[1/5] Downloading bash ${BASH_VERSION_PIN} and ${BASH_PATCHES} patches..."
if [ ! -f "$TARBALL" ]; then
    curl -fL --retry 3 -o "$TARBALL.part" "$BASH_URL"
    mv "$TARBALL.part" "$TARBALL"
fi
PATCHES=()
for i in $(seq -f %03g 1 "$BASH_PATCHES"); do
    p="$PATCH_DIR/bash53-$i"
    if [ ! -f "$p" ]; then
        curl -fsL --retry 3 -o "$p.part" "$BASH_PATCH_URL/bash53-$i"
        mv "$p.part" "$p"
    fi
    PATCHES+=("$p")
done

echo "[2/5] Verifying SHA-256 checksums..."
if ! echo "$BASH_SHA256  $TARBALL" | sha256sum -c --quiet; then
    rm -f "$TARBALL"
    echo "[ERR] Checksum mismatch: deleted $TARBALL." >&2
    exit 1
fi
if [ "$(cat "${PATCHES[@]}" | sha256sum | cut -d' ' -f1)" != "$BASH_PATCHES_SHA256" ]; then
    rm -rf "$PATCH_DIR"
    echo "[ERR] Patch checksum mismatch: deleted $PATCH_DIR." >&2
    exit 1
fi

echo "[3/5] Extracting and patching source..."
if [ ! -d "$SRC_DIR" ]; then
    rm -rf "$SRC_DIR.tmp"
    mkdir "$SRC_DIR.tmp"
    tar -xf "$TARBALL" -C "$SRC_DIR.tmp" --strip-components=1
    for p in "${PATCHES[@]}"; do
        patch -s -d "$SRC_DIR.tmp" -p0 < "$p"
    done
    for p in "$PROJECT_ROOT/scripts/patches/"bash-*.patch; do
        patch -s -d "$SRC_DIR.tmp" -p1 < "$p"
    done
    mv "$SRC_DIR.tmp" "$SRC_DIR"
fi

echo "[4/5] Configuring and building static bash with musl-gcc..."
# SYS_BASHRC: interactive shells read /etc/bash.bashrc (system prompt and defaults).
# Without curses, bash uses its bundled termcap; its own malloc is skipped for musl.
LOG="$WORK_DIR/build.log"
: > "$LOG"
if ! { [ -f "$SRC_DIR/Makefile" ] || (cd "$SRC_DIR" && \
        CC=musl-gcc CFLAGS="-O2" CPPFLAGS='-DSYS_BASHRC=\"/etc/bash.bashrc\"' \
        ./configure --enable-static-link --without-bash-malloc --disable-nls >>"$LOG" 2>&1); } || \
   ! make -C "$SRC_DIR" -j"$(nproc)" bash >>"$LOG" 2>&1; then
    tail -n 40 "$LOG" >&2
    echo "[ERR] bash build failed (full log: $LOG)" >&2
    exit 1
fi

echo "[5/5] Installing into $OUT_DIR..."
rm -rf "$OUT_DIR"
mkdir -p "$OUT_DIR"
cp "$SRC_DIR/bash" "$OUT_DIR/bash"
strip "$OUT_DIR/bash"
cp "$SRC_DIR/COPYING" "$OUT_DIR/COPYING"

echo "Done! Built static bash ${BASH_VERSION_PIN} (patch level ${BASH_PATCHES}) into $OUT_DIR"
