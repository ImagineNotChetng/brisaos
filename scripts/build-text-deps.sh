#!/usr/bin/env bash
# Downloads pinned FreeType, HarfBuzz, Inter, and Cascadia Mono archives, verifies
# their SHA-256 checksums, compiles static libraries with musl-gcc into
# build/freetype/ and build/harfbuzz/, and stages fonts into build/fonts/.
set -euo pipefail

FREETYPE_VERSION="2.14.3"
FREETYPE_SHA256="36bc4f1cc413335368ee656c42afca65c5a3987e8768cc28cf11ba775e785a5f"
FREETYPE_URL="https://download.savannah.gnu.org/releases/freetype/freetype-${FREETYPE_VERSION}.tar.xz"

HARFBUZZ_VERSION="15.2.0"
HARFBUZZ_SHA256="e2ec49090744383cdbe7df808c1cedaafba06a97be8dc4211fe546ba585f12cb"
HARFBUZZ_URL="https://github.com/harfbuzz/harfbuzz/releases/download/${HARFBUZZ_VERSION}/harfbuzz-${HARFBUZZ_VERSION}.tar.xz"

INTER_VERSION="4.1"
INTER_SHA256="9883fdd4a49d4fb66bd8177ba6625ef9a64aa45899767dde3d36aa425756b11e"
INTER_URL="https://github.com/rsms/inter/releases/download/v${INTER_VERSION}/Inter-${INTER_VERSION}.zip"

CASCADIA_COMMIT="3dd78844021e948ceb633d1dcee3f7885561b5d9"
CASCADIA_TTF_SHA256="78864a1b4d03767a44731454a6f24c6b7d6e93fb5f62932860eb02e409cd50cb"
CASCADIA_TTF_URL="https://raw.githubusercontent.com/google/fonts/${CASCADIA_COMMIT}/ofl/cascadiamono/CascadiaMono%5Bwght%5D.ttf"
CASCADIA_OFL_SHA256="82c05d6c53dfa0c9025985c19e371810020b74ed2c61d51d370f2a8ab2506d52"
CASCADIA_OFL_URL="https://raw.githubusercontent.com/google/fonts/${CASCADIA_COMMIT}/ofl/cascadiamono/OFL.txt"

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
FT_OUT="$BUILD_DIR/freetype"
HB_OUT="$BUILD_DIR/harfbuzz"
FONTS_OUT="$BUILD_DIR/fonts"
WORK_DIR="${TEXT_DEPS_WORK_DIR:-$HOME/.cache/winlinux-text}"

if [ -f "$FT_OUT/lib/libfreetype.a" ] && [ -f "$FT_OUT/include/ft2build.h" ] && \
   [ -f "$HB_OUT/lib/libharfbuzz.a" ] && [ -f "$HB_OUT/include/hb.h" ] && \
   [ -f "$FONTS_OUT/Inter-Regular.ttf" ] && [ -f "$FONTS_OUT/Inter-SemiBold.ttf" ] && \
   [ -f "$FONTS_OUT/Inter-OFL.txt" ] && [ -f "$FONTS_OUT/CascadiaMono.ttf" ] && \
   [ -f "$FONTS_OUT/CascadiaMono-OFL.txt" ]; then
    exit 0
fi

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

echo "[1/4] Downloading and verifying FreeType, HarfBuzz, and fonts..."
FT_TAR="$WORK_DIR/freetype-${FREETYPE_VERSION}.tar.xz"
HB_TAR="$WORK_DIR/harfbuzz-${HARFBUZZ_VERSION}.tar.xz"
INTER_ZIP="$WORK_DIR/Inter-${INTER_VERSION}.zip"
CASCADIA_TTF="$WORK_DIR/CascadiaMono.ttf"
CASCADIA_OFL="$WORK_DIR/CascadiaMono-OFL.txt"

download_and_verify "$FREETYPE_URL" "$FT_TAR" "$FREETYPE_SHA256"
download_and_verify "$HARFBUZZ_URL" "$HB_TAR" "$HARFBUZZ_SHA256"
download_and_verify "$INTER_URL" "$INTER_ZIP" "$INTER_SHA256"
download_and_verify "$CASCADIA_TTF_URL" "$CASCADIA_TTF" "$CASCADIA_TTF_SHA256"
download_and_verify "$CASCADIA_OFL_URL" "$CASCADIA_OFL" "$CASCADIA_OFL_SHA256"

FT_SRC="$WORK_DIR/freetype-${FREETYPE_VERSION}"
HB_SRC="$WORK_DIR/harfbuzz-${HARFBUZZ_VERSION}"

if [ ! -d "$FT_SRC" ]; then
    rm -rf "$FT_SRC.tmp"
    mkdir "$FT_SRC.tmp"
    tar -xf "$FT_TAR" -C "$FT_SRC.tmp" --strip-components=1
    mv "$FT_SRC.tmp" "$FT_SRC"
fi
if [ ! -d "$HB_SRC" ]; then
    rm -rf "$HB_SRC.tmp"
    mkdir "$HB_SRC.tmp"
    tar -xf "$HB_TAR" -C "$HB_SRC.tmp" --strip-components=1
    mv "$HB_SRC.tmp" "$HB_SRC"
fi

echo "[2/4] Building trimmed static FreeType ${FREETYPE_VERSION} with musl-gcc..."
if [ ! -f "$FT_OUT/lib/libfreetype.a" ] || [ ! -f "$FT_OUT/include/ft2build.h" ]; then
    FT_OBJ_DIR="$WORK_DIR/ft-obj-${FREETYPE_VERSION}"
    rm -rf "$FT_OBJ_DIR"
    mkdir -p "$FT_OBJ_DIR/config"

    cat > "$FT_OBJ_DIR/config/ftmodule.h" <<'EOF'
FT_USE_MODULE( FT_Driver_ClassRec, tt_driver_class )
FT_USE_MODULE( FT_Driver_ClassRec, cff_driver_class )
FT_USE_MODULE( FT_Module_Class, sfnt_module_class )
FT_USE_MODULE( FT_Module_Class, autofit_module_class )
FT_USE_MODULE( FT_Module_Class, pshinter_module_class )
FT_USE_MODULE( FT_Module_Class, psaux_module_class )
FT_USE_MODULE( FT_Module_Class, psnames_module_class )
FT_USE_MODULE( FT_Renderer_Class, ft_smooth_renderer_class )
EOF

    cp "$FT_SRC/include/freetype/config/ftoption.h" "$FT_OBJ_DIR/config/ftoption.h"
    sed -i \
        -e 's/^#define FT_CONFIG_OPTION_USE_ZLIB/\/\* #undef FT_CONFIG_OPTION_USE_ZLIB \*\//' \
        -e 's/^#define FT_CONFIG_OPTION_USE_BZIP2/\/\* #undef FT_CONFIG_OPTION_USE_BZIP2 \*\//' \
        -e 's/^#define FT_CONFIG_OPTION_USE_PNG/\/\* #undef FT_CONFIG_OPTION_USE_PNG \*\//' \
        -e 's/^#define FT_CONFIG_OPTION_USE_HARFBUZZ/\/\* #undef FT_CONFIG_OPTION_USE_HARFBUZZ \*\//' \
        -e 's/^#define FT_CONFIG_OPTION_USE_BROTLI/\/\* #undef FT_CONFIG_OPTION_USE_BROTLI \*\//' \
        "$FT_OBJ_DIR/config/ftoption.h"

    FT_SRCS=(
        src/base/ftsystem.c
        src/base/ftinit.c
        src/base/ftdebug.c
        src/base/ftbase.c
        src/base/ftbbox.c
        src/base/ftbitmap.c
        src/base/ftglyph.c
        src/base/ftmm.c
        src/truetype/truetype.c
        src/cff/cff.c
        src/sfnt/sfnt.c
        src/autofit/autofit.c
        src/pshinter/pshinter.c
        src/psaux/psaux.c
        src/psnames/psnames.c
        src/smooth/smooth.c
    )
    FT_OBJS=()
    for s in "${FT_SRCS[@]}"; do
        obj="$FT_OBJ_DIR/$(basename "$s" .c).o"
        musl-gcc -O2 -ffunction-sections -fdata-sections -DFT2_BUILD_LIBRARY \
            -DFT_CONFIG_MODULES_H="<ftmodule.h>" -DFT_CONFIG_OPTIONS_H="<ftoption.h>" \
            -I"$FT_OBJ_DIR/config" -I"$FT_SRC/include" \
            -c "$FT_SRC/$s" -o "$obj"
        FT_OBJS+=("$obj")
    done

    rm -rf "$FT_OUT"
    mkdir -p "$FT_OUT/lib" "$FT_OUT/include"
    ar rcs "$FT_OUT/lib/libfreetype.a" "${FT_OBJS[@]}"
    cp -r "$FT_SRC/include/ft2build.h" "$FT_SRC/include/freetype" "$FT_OUT/include/"
    cp "$FT_OBJ_DIR/config/ftmodule.h" "$FT_OBJ_DIR/config/ftoption.h" "$FT_OUT/include/freetype/config/"
fi

echo "[3/4] Building static HarfBuzz ${HARFBUZZ_VERSION} (HB_LEAN) with musl-gcc..."
if [ ! -f "$HB_OUT/lib/libharfbuzz.a" ] || [ ! -f "$HB_OUT/include/hb.h" ]; then
    CXX_VER="$(g++ -dumpversion | cut -d. -f1)"
    HB_OBJ="$WORK_DIR/harfbuzz-${HARFBUZZ_VERSION}-lean.o"
    REALGCC=g++ musl-gcc -std=c++17 -fno-exceptions -fno-rtti -O2 \
        -ffunction-sections -fdata-sections \
        -isystem "/usr/include/c++/${CXX_VER}" \
        -isystem "/usr/include/x86_64-linux-gnu/c++/${CXX_VER}" \
        '-D__GLIBC_PREREQ(a,b)=0' -DHB_NO_MT -DHB_LEAN \
        -I"$HB_SRC/src" -c "$HB_SRC/src/harfbuzz.cc" -o "$HB_OBJ"

    rm -rf "$HB_OUT"
    mkdir -p "$HB_OUT/lib" "$HB_OUT/include"
    ar rcs "$HB_OUT/lib/libharfbuzz.a" "$HB_OBJ"
    cp "$HB_SRC/src/"hb*.h "$HB_OUT/include/"
fi

echo "[4/4] Staging Inter and Cascadia Mono fonts..."
mkdir -p "$FONTS_OUT"
python3 - "$INTER_ZIP" "$FONTS_OUT" <<'EOF'
import os, shutil, sys, zipfile

zip_path, out_dir = sys.argv[1], sys.argv[2]
mapping = [
    ("extras/ttf/Inter-Regular.ttf", "Inter-Regular.ttf"),
    ("extras/ttf/Inter-SemiBold.ttf", "Inter-SemiBold.ttf"),
    ("LICENSE.txt", "Inter-OFL.txt"),
]
with zipfile.ZipFile(zip_path) as zf:
    for src, dst in mapping:
        with zf.open(src) as fin, open(os.path.join(out_dir, dst), "wb") as fout:
            shutil.copyfileobj(fin, fout)
EOF
cp "$CASCADIA_TTF" "$FONTS_OUT/CascadiaMono.ttf"
cp "$CASCADIA_OFL" "$FONTS_OUT/CascadiaMono-OFL.txt"

echo "Done! Installed FreeType ${FREETYPE_VERSION}, HarfBuzz ${HARFBUZZ_VERSION}, and fonts."
