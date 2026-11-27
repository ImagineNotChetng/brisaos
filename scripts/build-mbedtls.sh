#!/usr/bin/env bash
# Downloads mbedTLS 3.6 LTS, verifies its SHA-256 checksum, builds static
# libraries with musl-gcc, and installs headers/archives into build/mbedtls/.
set -euo pipefail

MBEDTLS_VERSION="3.6.8"
MBEDTLS_SHA256="bc54b818e87f49c0b3281dd85d24adaede0e63b4e822e3fbd49c005a38b9595b"
MBEDTLS_URL="https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-${MBEDTLS_VERSION}/mbedtls-${MBEDTLS_VERSION}.tar.bz2"

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
OUT_DIR="$BUILD_DIR/mbedtls"
WORK_DIR="${MBEDTLS_WORK_DIR:-$HOME/.cache/winlinux-mbedtls}"
TARBALL="$WORK_DIR/mbedtls-${MBEDTLS_VERSION}.tar.bz2"
SRC_DIR="$WORK_DIR/mbedtls-${MBEDTLS_VERSION}"

if [ -f "$OUT_DIR/lib/libmbedtls.a" ] && [ -f "$OUT_DIR/lib/libmbedx509.a" ] && \
   [ -f "$OUT_DIR/lib/libmbedcrypto.a" ] && [ -f "$OUT_DIR/include/mbedtls/ssl.h" ]; then
    exit 0
fi

mkdir -p "$WORK_DIR" "$BUILD_DIR"
find "$WORK_DIR" -mindepth 1 -maxdepth 1 -name 'mbedtls-*' \
    ! -name "mbedtls-${MBEDTLS_VERSION}" ! -name "mbedtls-${MBEDTLS_VERSION}.tar.bz2" -exec rm -rf {} +

echo "[1/4] Downloading mbedTLS ${MBEDTLS_VERSION}..."
if [ ! -f "$TARBALL" ]; then
    curl -fL --retry 3 -o "$TARBALL.part" "$MBEDTLS_URL"
    mv "$TARBALL.part" "$TARBALL"
else
    echo "      Using cached $TARBALL"
fi

echo "[2/4] Verifying SHA-256 checksum..."
if ! echo "$MBEDTLS_SHA256  $TARBALL" | sha256sum -c --quiet; then
    rm -f "$TARBALL"
    echo "[ERR] Checksum mismatch: deleted $TARBALL." >&2
    exit 1
fi

echo "[3/4] Extracting source..."
if [ ! -d "$SRC_DIR" ]; then
    rm -rf "$SRC_DIR.tmp"
    mkdir "$SRC_DIR.tmp"
    tar -xf "$TARBALL" -C "$SRC_DIR.tmp" --strip-components=1
    mv "$SRC_DIR.tmp" "$SRC_DIR"
else
    echo "      Using existing $SRC_DIR"
fi

echo "[4/4] Building static mbedTLS libraries with musl-gcc..."
make -C "$SRC_DIR" -j"$(nproc)" CC=musl-gcc CFLAGS="-O2 -Wall -Wextra" lib

rm -rf "$OUT_DIR"
mkdir -p "$OUT_DIR/lib" "$OUT_DIR/include"
cp -r "$SRC_DIR/include/mbedtls" "$SRC_DIR/include/psa" "$OUT_DIR/include/"
cp "$SRC_DIR/library/libmbedtls.a" "$SRC_DIR/library/libmbedx509.a" \
   "$SRC_DIR/library/libmbedcrypto.a" "$OUT_DIR/lib/"

echo "Done! Installed mbedTLS ${MBEDTLS_VERSION} into $OUT_DIR"
