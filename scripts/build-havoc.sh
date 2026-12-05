#!/usr/bin/env bash
# Downloads pinned libxkbcommon and havoc (third-party Wayland terminal emulator, ADR 0015),
# verifies their SHA-256 checksums, builds static musl libxkbcommon into build/xkbcommon/,
# and builds the static musl /bin/havoc client binary into build/havoc.
set -euo pipefail

XKB_VERSION="1.13.2"
XKB_SHA256="acc4d5f7c3cbba5f9f8d08d8bdbeede84ecede46792f47929aa9321873385528"
XKB_URL="https://github.com/xkbcommon/libxkbcommon/archive/refs/tags/xkbcommon-${XKB_VERSION}.tar.gz"

HAVOC_COMMIT="ae9d676b8a16a89e392a0c2e19402686bf91f263"
HAVOC_SHORT="ae9d676b8a16"
HAVOC_SHA256="c75d2b9ba4020f2cfa6660b3b5c2e9460b5566cb522c07b8aab229db54f53be6"
HAVOC_URL="https://github.com/ii8/havoc/archive/${HAVOC_COMMIT}.tar.gz"

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
XKB_OUT="$BUILD_DIR/xkbcommon"
HAVOC_OUT="$BUILD_DIR/havoc"
WORK_DIR="${CLIENTS_WORK_DIR:-$HOME/.cache/winlinux-clients}"

if [ -f "$XKB_OUT/lib/libxkbcommon.a" ] && \
   [ -f "$XKB_OUT/include/xkbcommon/xkbcommon.h" ] && \
   [ -f "$XKB_OUT/include/xkbcommon/xkbcommon-compose.h" ] && \
   [ -x "$HAVOC_OUT" ]; then
    exit 0
fi

bash "$PROJECT_ROOT/scripts/build-wayland.sh"
WL_DIR="$BUILD_DIR/wayland"
SCANNER="$WL_DIR/bin/wayland-scanner"
WLP="$WL_DIR/share/wayland-protocols"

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

echo "[1/3] Downloading and verifying libxkbcommon ${XKB_VERSION} and havoc ${HAVOC_SHORT}..."
XKB_TAR="$WORK_DIR/libxkbcommon-${XKB_VERSION}.tar.gz"
HAVOC_TAR="$WORK_DIR/havoc-${HAVOC_SHORT}.tar.gz"
download_and_verify "$XKB_URL" "$XKB_TAR" "$XKB_SHA256"
download_and_verify "$HAVOC_URL" "$HAVOC_TAR" "$HAVOC_SHA256"

XKB_SRC="$WORK_DIR/libxkbcommon-${XKB_VERSION}"
HAVOC_SRC="$WORK_DIR/havoc-${HAVOC_SHORT}"
extract_dir "$XKB_TAR" "$XKB_SRC"
extract_dir "$HAVOC_TAR" "$HAVOC_SRC"

OBJ_DIR="$WORK_DIR/obj"
rm -rf "$OBJ_DIR" "$XKB_OUT" "$HAVOC_OUT"
mkdir -p "$OBJ_DIR/xkb" "$OBJ_DIR/havoc" "$XKB_OUT/lib" "$XKB_OUT/include/xkbcommon"

echo "[2/3] Building static libxkbcommon ${XKB_VERSION} with musl-gcc..."
XKB_GEN="$OBJ_DIR/xkb-gen"
mkdir -p "$XKB_GEN"

cat > "$XKB_GEN/config.h" << EOF
#define EXIT_INVALID_USAGE 2
#define LIBXKBCOMMON_VERSION "${XKB_VERSION}"
#define LIBXKBCOMMON_TOOL_PATH "/usr/libexec/xkbcommon"
#define _GNU_SOURCE 1
#define DFLT_XKB_LEGACY_ROOT "/usr/share/X11/xkb"
#define DFLT_XKB_CONFIG_ROOT "/usr/share/X11/xkb"
#define DFLT_XKB_CONFIG_EXTRA_PATH "/etc/xkb"
#define XLOCALEDIR "/usr/share/X11/locale"
#define DEFAULT_XKB_RULES "evdev"
#define DEFAULT_XKB_MODEL "pc105"
#define DEFAULT_XKB_LAYOUT "us"
#define DEFAULT_XKB_VARIANT NULL
#define DEFAULT_XKB_OPTIONS NULL
#define HAVE_UNISTD_H 1
#define HAVE_DIRENT_H 1
#define HAVE_XKB_EXTENSIONS_DIRECTORIES 1
#define HAVE___BUILTIN_EXPECT 1
#define HAVE_EACCESS 1
#define HAVE_EUIDACCESS 1
#define HAVE_MMAP 1
#define HAVE_MKOSTEMP 1
#define HAVE_POSIX_FALLOCATE 1
#define HAVE_STRNDUP 1
#define HAVE_ASPRINTF 1
#define HAVE_OPEN_MEMSTREAM 1
#define HAVE_SECURE_GETENV 1
#define HAVE_REAL_PATH 1
EOF

bison --defines="$XKB_GEN/parser.h" -o "$XKB_GEN/parser.c" -p _xkbcommon_ \
    "$XKB_SRC/src/xkbcomp/parser.y"

XKB_CFLAGS=(
    -O2 -std=c11 -ffunction-sections -fdata-sections -fvisibility=hidden
    -I"$XKB_GEN" -I"$XKB_SRC" -I"$XKB_SRC/include" -I"$XKB_SRC/src" -I"$XKB_SRC/src/xkbcomp"
)

XKB_SRCS=(
    src/compose/parser.c
    src/compose/paths.c
    src/compose/state.c
    src/compose/table.c
    src/xkbcomp/action.c
    src/xkbcomp/ast-build.c
    src/xkbcomp/compat.c
    src/xkbcomp/expr.c
    src/xkbcomp/include.c
    src/xkbcomp/keycodes.c
    src/xkbcomp/keymap.c
    src/xkbcomp/keymap-dump.c
    src/xkbcomp/keywords.c
    src/xkbcomp/rules.c
    src/xkbcomp/scanner.c
    src/xkbcomp/symbols.c
    src/xkbcomp/types.c
    src/xkbcomp/vmod.c
    src/xkbcomp/xkbcomp.c
    src/atom.c
    src/context.c
    src/context-priv.c
    src/keysym.c
    src/keysym-case-mappings.c
    src/keysym-utf.c
    src/keymap.c
    src/keymap-compare.c
    src/keymap-priv.c
    src/rmlvo.c
    src/scanner-utils.c
    src/state.c
    src/text.c
    src/utf8.c
    src/utf8-decoding.c
    src/utils.c
    src/utils-paths.c
)

XKB_OBJS=()
for rel in "${XKB_SRCS[@]}"; do
    obj="$OBJ_DIR/xkb/$(echo "$rel" | tr '/' '_').o"
    musl-gcc "${XKB_CFLAGS[@]}" -c "$XKB_SRC/$rel" -o "$obj"
    XKB_OBJS+=("$obj")
done
musl-gcc "${XKB_CFLAGS[@]}" -c "$XKB_GEN/parser.c" -o "$OBJ_DIR/xkb/parser.o"
XKB_OBJS+=("$OBJ_DIR/xkb/parser.o")

ar rcs "$XKB_OUT/lib/libxkbcommon.a" "${XKB_OBJS[@]}"
cp "$XKB_SRC/include/xkbcommon/xkbcommon.h" \
   "$XKB_SRC/include/xkbcommon/xkbcommon-compat.h" \
   "$XKB_SRC/include/xkbcommon/xkbcommon-compose.h" \
   "$XKB_SRC/include/xkbcommon/xkbcommon-keysyms.h" \
   "$XKB_SRC/include/xkbcommon/xkbcommon-names.h" \
   "$XKB_OUT/include/xkbcommon/"

echo "[3/3] Building static third-party Wayland terminal havoc ${HAVOC_SHORT}..."
HAVOC_GEN="$OBJ_DIR/havoc-gen"
mkdir -p "$HAVOC_GEN"

HAVOC_PROTOS=(
    "xdg-shell|$WLP/stable/xdg-shell/xdg-shell.xml"
    "xdg-decoration-unstable-v1|$WLP/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml"
    "primary-selection-unstable-v1|$WLP/unstable/primary-selection/primary-selection-unstable-v1.xml"
    "viewporter|$WLP/stable/viewporter/viewporter.xml"
    "fractional-scale-v1|$WLP/staging/fractional-scale/fractional-scale-v1.xml"
)

HAVOC_OBJS=()
HAVOC_CFLAGS=(
    -O2 -DNDEBUG -DVERSION="\"0.7.0-${HAVOC_SHORT}\"" -D_XOPEN_SOURCE=700
    -ffunction-sections -fdata-sections
    -I"$HAVOC_GEN" -I"$HAVOC_SRC"
    -isystem "$WL_DIR/include" -isystem "$XKB_OUT/include"
)

for entry in "${HAVOC_PROTOS[@]}"; do
    name="${entry%%|*}"
    xml="${entry#*|}"
    "$SCANNER" client-header < "$xml" > "$HAVOC_GEN/${name}.h"
    "$SCANNER" private-code  < "$xml" > "$HAVOC_GEN/${name}.c"
    obj="$OBJ_DIR/havoc/${name}.o"
    musl-gcc "${HAVOC_CFLAGS[@]}" -c "$HAVOC_GEN/${name}.c" -o "$obj"
    HAVOC_OBJS+=("$obj")
done

HAVOC_SRCS=(
    main.c
    glyph.c
    tsm/wcwidth.c
    tsm/shl-htable.c
    tsm/tsm-render.c
    tsm/tsm-screen.c
    tsm/tsm-selection.c
    tsm/tsm-unicode.c
    tsm/tsm-vte-charsets.c
    tsm/tsm-vte.c
)

for rel in "${HAVOC_SRCS[@]}"; do
    obj="$OBJ_DIR/havoc/$(echo "$rel" | tr '/' '_').o"
    musl-gcc "${HAVOC_CFLAGS[@]}" -c "$HAVOC_SRC/$rel" -o "$obj"
    HAVOC_OBJS+=("$obj")
done

musl-gcc -static -Wl,--gc-sections "${HAVOC_OBJS[@]}" \
    "$WL_DIR/lib/libwayland-cursor.a" \
    "$WL_DIR/lib/libwayland-client.a" \
    "$WL_DIR/lib/libffi.a" \
    "$XKB_OUT/lib/libxkbcommon.a" \
    -lm -lutil -o "$HAVOC_OUT"
strip "$HAVOC_OUT"

echo "Done! Installed static libxkbcommon ${XKB_VERSION} into $XKB_OUT and havoc into $HAVOC_OUT"
