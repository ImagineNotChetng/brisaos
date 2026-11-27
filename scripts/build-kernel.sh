#!/usr/bin/env bash
# Downloads a pinned Linux kernel release, verifies its checksum, builds it
# with kernel/minimal.config and copies the result to build/bzImage.
#
# The source tree is kept outside the repository, in $KERNEL_WORK_DIR
# (default: ~/.cache/winlinux-kernel), because building on a Windows drive
# (/mnt/...) from WSL is very slow. Running the script again reuses the
# download and rebuilds only what changed.
set -euo pipefail

KERNEL_VERSION="6.18.65"
# From https://cdn.kernel.org/pub/linux/kernel/v6.x/sha256sums.asc
KERNEL_SHA256="c92606f956f09dc50b5a0e2af9e86763fce27ada1647de97f8d1ac8cfc95801d"
KERNEL_URL="https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-$KERNEL_VERSION.tar.xz"

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
WORK_DIR="${KERNEL_WORK_DIR:-$HOME/.cache/winlinux-kernel}"
TARBALL="$WORK_DIR/linux-$KERNEL_VERSION.tar.xz"
SRC_DIR="$WORK_DIR/linux-$KERNEL_VERSION"

mkdir -p "$WORK_DIR" "$BUILD_DIR"
# Drop trees and tarballs of other kernel versions so the work dir (cached by CI) stays small.
find "$WORK_DIR" -mindepth 1 -maxdepth 1 -name 'linux-*' \
    ! -name "linux-$KERNEL_VERSION" ! -name "linux-$KERNEL_VERSION.tar.xz" -exec rm -rf {} +

echo "[1/5] Downloading Linux $KERNEL_VERSION..."
if [ ! -f "$TARBALL" ]; then
    curl -fL --retry 3 -o "$TARBALL.part" "$KERNEL_URL"
    mv "$TARBALL.part" "$TARBALL"
else
    echo "      Using cached $TARBALL"
fi

echo "[2/5] Verifying SHA-256 checksum..."
if ! echo "$KERNEL_SHA256  $TARBALL" | sha256sum -c --quiet; then
    rm -f "$TARBALL"
    echo "[ERR] Checksum mismatch: deleted $TARBALL. Run the script again to re-download." >&2
    exit 1
fi

echo "[3/5] Extracting source..."
if [ ! -d "$SRC_DIR" ]; then
    # Extract to a temporary directory first so an interrupted run never leaves a half-extracted tree.
    rm -rf "$SRC_DIR.tmp"
    mkdir "$SRC_DIR.tmp"
    tar -xf "$TARBALL" -C "$SRC_DIR.tmp" --strip-components=1
    mv "$SRC_DIR.tmp" "$SRC_DIR"
else
    echo "      Using existing $SRC_DIR"
fi

echo "[4/5] Building bzImage and modules with kernel/minimal.config..."
cp "$PROJECT_ROOT/kernel/minimal.config" "$SRC_DIR/.config"
# Fixed build user/host so the kernel banner does not embed the local machine's names.
export KBUILD_BUILD_USER="winlinux" KBUILD_BUILD_HOST="winlinux"
make -C "$SRC_DIR" olddefconfig
make -C "$SRC_DIR" -j"$(nproc)" bzImage modules

echo "[5/5] Copying bzImage and installing stripped modules into build/modules..."
cp "$SRC_DIR/arch/x86/boot/bzImage" "$BUILD_DIR/bzImage"
MOD_STAGE="$WORK_DIR/modules-stage"
rm -rf "$MOD_STAGE" "$BUILD_DIR/modules"
# modules_install runs depmod, which writes modules.dep and modules.alias for modprobe.
make -C "$SRC_DIR" INSTALL_MOD_PATH="$MOD_STAGE" INSTALL_MOD_STRIP=1 modules_install
mv "$MOD_STAGE/lib/modules" "$BUILD_DIR/modules"
rm -f "$BUILD_DIR/modules/"*/build "$BUILD_DIR/modules/"*/source
rm -rf "$MOD_STAGE"

echo "Done! Created: $BUILD_DIR/bzImage and $BUILD_DIR/modules/$(ls "$BUILD_DIR/modules")"
