#!/usr/bin/env bash
set -e

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
STAGE_DIR="/tmp/winlinux-initramfs"

mkdir -p "$BUILD_DIR"

echo "[1/4] Compiling init..."
musl-gcc -static -Wall -Wextra -Werror -O2 -I"$PROJECT_ROOT/init" \
    "$PROJECT_ROOT/init/init.c" "$PROJECT_ROOT/init/service.c" -o "$BUILD_DIR/init"

echo "[2/4] Compiling shell and utilities..."
musl-gcc -static -Wall -Wextra -Werror -O2 -I"$PROJECT_ROOT/src/shell" \
    "$PROJECT_ROOT/src/shell/shell.c" "$PROJECT_ROOT/src/shell/parser.c" \
    "$PROJECT_ROOT/src/shell/exec.c" "$PROJECT_ROOT/src/shell/lineedit.c" -o "$BUILD_DIR/sh"
musl-gcc -static -Wall -Wextra -Werror -O2 "$PROJECT_ROOT/src/utils/echo.c" -o "$BUILD_DIR/echo"
musl-gcc -static -Wall -Wextra -Werror -O2 "$PROJECT_ROOT/src/utils/grep.c" -o "$BUILD_DIR/grep"
musl-gcc -static -Wall -Wextra -Werror -O2 "$PROJECT_ROOT/src/utils/sleep.c" -o "$BUILD_DIR/sleep"
musl-gcc -static -Wall -Wextra -Werror -O2 "$PROJECT_ROOT/src/utils/chmod.c" -o "$BUILD_DIR/chmod"

echo "[3/4] Preparing minimal root filesystem..."
rm -rf "$STAGE_DIR"
mkdir -p "$STAGE_DIR"/{bin,dev,etc/services.d,proc,root,run,sys,tmp}
cp "$BUILD_DIR/init" "$STAGE_DIR/init"
cp "$BUILD_DIR/sh" "$STAGE_DIR/bin/sh"
cp "$BUILD_DIR/echo" "$STAGE_DIR/bin/echo"
cp "$BUILD_DIR/grep" "$STAGE_DIR/bin/grep"
cp "$BUILD_DIR/sleep" "$STAGE_DIR/bin/sleep"
cp "$BUILD_DIR/chmod" "$STAGE_DIR/bin/chmod"
cp "$PROJECT_ROOT/etc/hostname" "$STAGE_DIR/etc/hostname"
cp "$PROJECT_ROOT/etc/services.d/"*.conf "$STAGE_DIR/etc/services.d/"
chmod 0755 "$STAGE_DIR/init" "$STAGE_DIR/bin/sh" "$STAGE_DIR/bin/echo" "$STAGE_DIR/bin/grep" "$STAGE_DIR/bin/sleep" "$STAGE_DIR/bin/chmod"
chmod 0644 "$STAGE_DIR/etc/hostname" "$STAGE_DIR/etc/services.d/"*.conf

echo "[4/4] Packaging initramfs.cpio.gz..."
(cd "$STAGE_DIR" && find . -print0 | cpio --null -ov --format=newc | gzip -9 > "$BUILD_DIR/initramfs.cpio.gz")

echo "Done! Created: $BUILD_DIR/initramfs.cpio.gz"