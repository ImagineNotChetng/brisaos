#!/usr/bin/env bash
set -e

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
STAGE_DIR="/tmp/winlinux-initramfs"

mkdir -p "$BUILD_DIR"

echo "[1/4] Compiling init..."
gcc -static -Wall -Wextra -Werror -O2 "$PROJECT_ROOT/init/init.c" -o "$BUILD_DIR/init"

echo "[2/4] Compiling shell..."
gcc -static -Wall -Wextra -Werror -O2 "$PROJECT_ROOT/src/shell/shell.c" -o "$BUILD_DIR/sh"

echo "[3/4] Preparing minimal root filesystem..."
rm -rf "$STAGE_DIR"
mkdir -p "$STAGE_DIR"/{bin,dev,etc,proc,root,run,sys,tmp}
cp "$BUILD_DIR/init" "$STAGE_DIR/init"
cp "$BUILD_DIR/sh" "$STAGE_DIR/bin/sh"
cp "$PROJECT_ROOT/etc/hostname" "$STAGE_DIR/etc/hostname"
chmod 0755 "$STAGE_DIR/init" "$STAGE_DIR/bin/sh"
chmod 0644 "$STAGE_DIR/etc/hostname"

echo "[4/4] Packaging initramfs.cpio.gz..."
(cd "$STAGE_DIR" && find . -print0 | cpio --null -ov --format=newc | gzip -9 > "$BUILD_DIR/initramfs.cpio.gz")

echo "Done! Created: $BUILD_DIR/initramfs.cpio.gz"