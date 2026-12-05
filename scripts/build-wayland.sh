#!/usr/bin/env bash
# Downloads pinned libffi, libwayland, and wayland-protocols archives, verifies
# their SHA-256 checksums, builds host wayland-scanner (with libexpat) and static
# musl libraries (libffi.a, libwayland-server.a, libwayland-client.a) into
# build/wayland/.
set -euo pipefail

LIBFFI_VERSION="3.8.2"
LIBFFI_SHA256="a699fda2b090c4b46cb79cf60c4dacfce480eb05742c0de66acf3af174a47f92"
LIBFFI_URL="https://github.com/libffi/libffi/releases/download/v${LIBFFI_VERSION}/libffi-${LIBFFI_VERSION}.tar.gz"

WAYLAND_VERSION="1.26.0"
WAYLAND_SHA256="64176eaa46e4969903e286f8e5ef8331affc17fdf03ac9b58381d2b23162b7a3"
WAYLAND_URL="https://gitlab.freedesktop.org/wayland/wayland/-/releases/${WAYLAND_VERSION}/downloads/wayland-${WAYLAND_VERSION}.tar.xz"

WAYLAND_PROTOCOLS_VERSION="1.50"
WAYLAND_PROTOCOLS_SHA256="4460c20cfcf68b994a5ee206ed15fc19ad312f16c96075186e83b0e3f4aa48a5"
WAYLAND_PROTOCOLS_URL="https://gitlab.freedesktop.org/wayland/wayland-protocols/-/releases/${WAYLAND_PROTOCOLS_VERSION}/downloads/wayland-protocols-${WAYLAND_PROTOCOLS_VERSION}.tar.xz"

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
OUT_DIR="$BUILD_DIR/wayland"
WORK_DIR="${WAYLAND_WORK_DIR:-$HOME/.cache/winlinux-wayland}"

if [ -x "$OUT_DIR/bin/wayland-scanner" ] && \
   [ -f "$OUT_DIR/lib/libffi.a" ] && \
   [ -f "$OUT_DIR/lib/libwayland-server.a" ] && \
   [ -f "$OUT_DIR/lib/libwayland-client.a" ] && \
   [ -f "$OUT_DIR/lib/libwayland-cursor.a" ] && \
   [ -f "$OUT_DIR/include/wayland-server.h" ] && \
   [ -f "$OUT_DIR/include/wayland-server-protocol.h" ] && \
   [ -f "$OUT_DIR/include/wayland-client.h" ] && \
   [ -f "$OUT_DIR/include/wayland-client-protocol.h" ] && \
   [ -f "$OUT_DIR/include/wayland-cursor.h" ] && \
   [ -f "$OUT_DIR/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml" ]; then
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

echo "[1/5] Downloading and verifying libffi, libwayland, and wayland-protocols..."
FFI_TAR="$WORK_DIR/libffi-${LIBFFI_VERSION}.tar.gz"
WL_TAR="$WORK_DIR/wayland-${WAYLAND_VERSION}.tar.xz"
WLP_TAR="$WORK_DIR/wayland-protocols-${WAYLAND_PROTOCOLS_VERSION}.tar.xz"

download_and_verify "$LIBFFI_URL" "$FFI_TAR" "$LIBFFI_SHA256"
download_and_verify "$WAYLAND_URL" "$WL_TAR" "$WAYLAND_SHA256"
download_and_verify "$WAYLAND_PROTOCOLS_URL" "$WLP_TAR" "$WAYLAND_PROTOCOLS_SHA256"

FFI_SRC="$WORK_DIR/libffi-${LIBFFI_VERSION}"
WL_SRC="$WORK_DIR/wayland-${WAYLAND_VERSION}"
WLP_SRC="$WORK_DIR/wayland-protocols-${WAYLAND_PROTOCOLS_VERSION}"

extract_dir "$FFI_TAR" "$FFI_SRC"
extract_dir "$WL_TAR" "$WL_SRC"
extract_dir "$WLP_TAR" "$WLP_SRC"

OBJ_DIR="$WORK_DIR/obj"
rm -rf "$OUT_DIR" "$OBJ_DIR"
mkdir -p "$OUT_DIR/bin" "$OUT_DIR/lib" "$OUT_DIR/include" "$OUT_DIR/share/wayland" "$OBJ_DIR"

echo "[2/5] Building static libffi ${LIBFFI_VERSION} with musl-gcc..."
FFI_BUILD="$OBJ_DIR/libffi"
mkdir -p "$FFI_BUILD"
(
    cd "$FFI_BUILD"
    CC=musl-gcc \
        CPPFLAGS="-isystem $BUILD_DIR/uapi" \
        CFLAGS="-O2 -ffunction-sections -fdata-sections -isystem $BUILD_DIR/uapi" \
        "$FFI_SRC/configure" --disable-shared --enable-static \
        --disable-docs --disable-multi-os-directory >/dev/null
    make -j"$(nproc)" >/dev/null
)
cp "$FFI_BUILD/.libs/libffi.a" "$OUT_DIR/lib/libffi.a"
cp "$FFI_BUILD/include/ffi.h" "$FFI_BUILD/include/ffitarget.h" "$OUT_DIR/include/"

echo "[3/5] Generating Wayland config and building host wayland-scanner..."
WL_GEN="$OBJ_DIR/wl-gen"
mkdir -p "$WL_GEN/src"

IFS=. read -r WL_MAJOR WL_MINOR WL_MICRO <<< "$WAYLAND_VERSION"
sed -e "s/@WAYLAND_VERSION@/${WAYLAND_VERSION}/g" \
    -e "s/@WAYLAND_VERSION_MAJOR@/${WL_MAJOR}/g" \
    -e "s/@WAYLAND_VERSION_MINOR@/${WL_MINOR}/g" \
    -e "s/@WAYLAND_VERSION_MICRO@/${WL_MICRO}/g" \
    "$WL_SRC/src/wayland-version.h.in" > "$WL_GEN/wayland-version.h"

musl_has_func() {
    local hdr="$1"
    local fn="$2"
    printf '#define _GNU_SOURCE\n#include <%s>\nint main(void){ void *p=(void*)%s; return p == 0; }\n' \
        "$hdr" "$fn" | musl-gcc -x c - -o /dev/null 2>/dev/null
}

{
    echo "#define PACKAGE \"wayland\""
    echo "#define PACKAGE_VERSION \"${WAYLAND_VERSION}\""
    echo "#define HAVE_SYS_PRCTL_H 1"
    echo "#define HAVE_ACCEPT4 1"
    echo "#define HAVE_MKOSTEMP 1"
    echo "#define HAVE_POSIX_FALLOCATE 1"
    echo "#define HAVE_PRCTL 1"
    echo "#define HAVE_MREMAP 1"
    echo "#define HAVE_STRNDUP 1"
    echo "#define HAVE_XUCRED_CR_PID 0"
    echo "#define HAVE_BROKEN_MSG_CMSG_CLOEXEC 0"
    if musl_has_func "sys/mman.h" "memfd_create"; then
        echo "#define HAVE_MEMFD_CREATE 1"
    fi
    if musl_has_func "unistd.h" "gettid"; then
        echo "#define HAVE_GETTID 1"
    fi
} > "$WL_GEN/config.h"

python3 "$WL_SRC/src/embed.py" "$WL_SRC/protocol/wayland.dtd" wayland_dtd > "$WL_GEN/wayland.dtd.h"

gcc -O2 -std=c99 -D_POSIX_C_SOURCE=200809L -include "$WL_GEN/config.h" \
    -I"$WL_GEN" -I"$WL_SRC/src" -I"$WL_SRC/protocol" \
    "$WL_SRC/src/scanner.c" "$WL_SRC/src/wayland-util.c" \
    -lexpat -o "$OUT_DIR/bin/wayland-scanner"

SCANNER="$OUT_DIR/bin/wayland-scanner"
"$SCANNER" -s server-header "$WL_SRC/protocol/wayland.xml" "$WL_GEN/wayland-server-protocol.h"
"$SCANNER" -s server-header -c "$WL_SRC/protocol/wayland.xml" "$WL_GEN/wayland-server-protocol-core.h"
"$SCANNER" -s client-header "$WL_SRC/protocol/wayland.xml" "$WL_GEN/wayland-client-protocol.h"
"$SCANNER" -s client-header -c "$WL_SRC/protocol/wayland.xml" "$WL_GEN/wayland-client-protocol-core.h"
"$SCANNER" -s public-code "$WL_SRC/protocol/wayland.xml" "$WL_GEN/wayland-protocol.c"

echo "[4/5] Building static libwayland-server, libwayland-client, and libwayland-cursor ${WAYLAND_VERSION}..."
WL_CFLAGS=(
    -O2 -std=c99 -D_POSIX_C_SOURCE=200809L
    -ffunction-sections -fdata-sections -fvisibility=hidden
    -I"$WL_GEN" -I"$WL_GEN/src" -I"$WL_SRC/src" -I"$OUT_DIR/include"
)

compile_wl() {
    local src="$1"
    local obj="$2"
    musl-gcc "${WL_CFLAGS[@]}" -c "$src" -o "$obj"
}

compile_wl "$WL_SRC/src/wayland-util.c"   "$OBJ_DIR/wayland-util.o"
compile_wl "$WL_SRC/src/connection.c"     "$OBJ_DIR/connection.o"
compile_wl "$WL_SRC/src/wayland-os.c"     "$OBJ_DIR/wayland-os.o"
compile_wl "$WL_GEN/wayland-protocol.c"   "$OBJ_DIR/wayland-protocol.o"
compile_wl "$WL_SRC/src/wayland-server.c" "$OBJ_DIR/wayland-server.o"
compile_wl "$WL_SRC/src/wayland-shm.c"    "$OBJ_DIR/wayland-shm.o"
compile_wl "$WL_SRC/src/event-loop.c"     "$OBJ_DIR/event-loop.o"
compile_wl "$WL_SRC/src/wayland-client.c" "$OBJ_DIR/wayland-client.o"

CURSOR_CFLAGS=(
    "${WL_CFLAGS[@]}"
    -I"$WL_SRC/cursor"
    -DICONDIR='"/usr/share/icons"'
)
musl-gcc "${CURSOR_CFLAGS[@]}" -c "$WL_SRC/cursor/wayland-cursor.c"   -o "$OBJ_DIR/wayland-cursor.o"
musl-gcc "${CURSOR_CFLAGS[@]}" -c "$WL_SRC/cursor/os-compatibility.c" -o "$OBJ_DIR/cursor-os-compat.o"
musl-gcc "${CURSOR_CFLAGS[@]}" -c "$WL_SRC/cursor/xcursor.c"          -o "$OBJ_DIR/xcursor.o"

ar rcs "$OUT_DIR/lib/libwayland-server.a" \
    "$OBJ_DIR/wayland-server.o" "$OBJ_DIR/wayland-shm.o" "$OBJ_DIR/event-loop.o" \
    "$OBJ_DIR/connection.o" "$OBJ_DIR/wayland-os.o" "$OBJ_DIR/wayland-util.o" \
    "$OBJ_DIR/wayland-protocol.o"

ar rcs "$OUT_DIR/lib/libwayland-client.a" \
    "$OBJ_DIR/wayland-client.o" \
    "$OBJ_DIR/connection.o" "$OBJ_DIR/wayland-os.o" "$OBJ_DIR/wayland-util.o" \
    "$OBJ_DIR/wayland-protocol.o"

ar rcs "$OUT_DIR/lib/libwayland-cursor.a" \
    "$OBJ_DIR/wayland-cursor.o" "$OBJ_DIR/cursor-os-compat.o" "$OBJ_DIR/xcursor.o"

cp "$WL_SRC/src/wayland-util.h" \
   "$WL_SRC/src/wayland-server.h" \
   "$WL_SRC/src/wayland-server-core.h" \
   "$WL_SRC/src/wayland-client.h" \
   "$WL_SRC/src/wayland-client-core.h" \
   "$WL_SRC/cursor/wayland-cursor.h" \
   "$WL_GEN/wayland-version.h" \
   "$WL_GEN/wayland-server-protocol.h" \
   "$WL_GEN/wayland-client-protocol.h" \
   "$OUT_DIR/include/"

echo "[5/5] Staging wayland-protocols ${WAYLAND_PROTOCOLS_VERSION}..."
cp "$WL_SRC/protocol/wayland.xml" "$WL_SRC/protocol/wayland.dtd" "$OUT_DIR/share/wayland/"
mkdir -p "$OUT_DIR/share/wayland-protocols"
cp -r "$WLP_SRC/stable" "$WLP_SRC/staging" "$WLP_SRC/unstable" "$OUT_DIR/share/wayland-protocols/"

echo "Done! Installed libffi ${LIBFFI_VERSION}, libwayland ${WAYLAND_VERSION}, and wayland-protocols ${WAYLAND_PROTOCOLS_VERSION} into $OUT_DIR"
