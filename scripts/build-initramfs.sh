#!/usr/bin/env bash
set -e

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
STAGE_DIR="/tmp/winlinux-initramfs"

echo "[1/3] Compiling init..."
gcc -static -Wall -Wextra -O2 "$PROJECT_ROOT/init/init.c" -o "$BUILD_DIR/init"

echo "[2/3] Preparing minimal root filesystem..."
rm -rf "$STAGE_DIR"
mkdir -p "$STAGE_DIR"/{dev,proc,sys}
cp "$BUILD_DIR/init" "$STAGE_DIR/init"
chmod 0755 "$STAGE_DIR/init"

echo "[3/3] Packaging initramfs.cpio.gz..."
(cd "$STAGE_DIR" && find . -print0 | cpio --null -ov --format=newc | gzip -9 > "$BUILD_DIR/initramfs.cpio.gz")

echo "Done! Created: "$BUILD_DIR/initramfs.cpio.gz"