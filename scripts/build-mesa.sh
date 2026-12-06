#!/usr/bin/env bash
# Downloads pinned zig, zlib, libdrm, and Mesa archives (plus pure-Python
# Mako/MarkupSafe if absent on host), verifies their SHA-256 checksums, and
# builds musl-targeted shared Mesa libraries (libdrm, libgbm, libEGL,
# libGLESv2, libgallium, dri_gbm) into build/mesa/.
set -euo pipefail

ZIG_VERSION="0.14.1"
ZIG_SHA256="24aeeec8af16c381934a6cd7d95c807a8cb2cf7df9fa40d359aa884195c4716c"
ZIG_URL="https://ziglang.org/download/${ZIG_VERSION}/zig-x86_64-linux-${ZIG_VERSION}.tar.xz"

ZLIB_VERSION="1.4"
ZLIB_SHA256="02dd159783677a749c04adbdd02b55b8a2bcc7e054f51b76b549199a916ad584"
ZLIB_URL="https://github.com/madler/zlib/releases/download/v${ZLIB_VERSION}/zlib-${ZLIB_VERSION}.tar.gz"

LIBDRM_VERSION="2.4.125"
LIBDRM_SHA256="d4bae92797a50f81a93524762e0410a49cd84cfa0f997795bc0172ac8fb1d96a"
LIBDRM_URL="https://dri.freedesktop.org/libdrm/libdrm-${LIBDRM_VERSION}.tar.xz"

MESA_VERSION="25.0.0"
MESA_SHA256="96a53501fd59679654273258c6c6a1055a20e352ee1429f0b123516c7190e5b0"
MESA_URL="https://archive.mesa3d.org/mesa-${MESA_VERSION}.tar.xz"

MARKUPSAFE_VERSION="3.0.2"
MARKUPSAFE_SHA256="ee55d3edf80167e48ea11a923c7386f4669df67d7994554387f84e7d8b0a2bf0"
MARKUPSAFE_URL="https://files.pythonhosted.org/packages/b2/97/5d42485e71dfc078108a86d6de8fa46db44a1a9295e89c5d6d4a06e23a62/markupsafe-${MARKUPSAFE_VERSION}.tar.gz"

MAKO_VERSION="1.3.10"
MAKO_SHA256="99579a6f39583fa7e5630a28c3c1f440e4e97a414b80372649c0ce338da2ea28"
MAKO_URL="https://files.pythonhosted.org/packages/9e/38/bd5b78a920a64d708fe6bc8e0a2c075e1389d53bef8413725c63ba041535/mako-${MAKO_VERSION}.tar.gz"

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
OUT_DIR="$BUILD_DIR/mesa"
WORK_DIR="${MESA_WORK_DIR:-$HOME/.cache/winlinux-mesa}"
IMAGELIBS_CACHE="${IMAGELIBS_WORK_DIR:-$HOME/.cache/winlinux-imagelibs}"

if [ -f "$OUT_DIR/lib/libdrm.so.2" ] && \
   [ -f "$OUT_DIR/lib/libgbm.so.1" ] && \
   [ -f "$OUT_DIR/lib/libEGL.so.1" ] && \
   [ -f "$OUT_DIR/lib/libGLESv2.so.2" ] && \
   [ -f "$OUT_DIR/lib/libz.so.1" ] && \
   [ -f "$OUT_DIR/lib/libgallium-${MESA_VERSION}.so" ] && \
   [ -f "$OUT_DIR/lib/gbm/dri_gbm.so" ] && \
   [ -f "$OUT_DIR/include/gbm.h" ] && \
   [ -f "$OUT_DIR/include/EGL/egl.h" ] && \
   [ -f "$OUT_DIR/include/GLES2/gl2.h" ] && \
   [ -f "$OUT_DIR/include/xf86drm.h" ]; then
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

echo "[1/5] Downloading and verifying zig, zlib, libdrm, and Mesa ${MESA_VERSION}..."
ZIG_TAR="$WORK_DIR/zig-x86_64-linux-${ZIG_VERSION}.tar.xz"
DRM_TAR="$WORK_DIR/libdrm-${LIBDRM_VERSION}.tar.xz"
MESA_TAR="$WORK_DIR/mesa-${MESA_VERSION}.tar.xz"
if [ -f "$IMAGELIBS_CACHE/zlib-${ZLIB_VERSION}.tar.gz" ]; then
    ZLIB_TAR="$IMAGELIBS_CACHE/zlib-${ZLIB_VERSION}.tar.gz"
else
    ZLIB_TAR="$WORK_DIR/zlib-${ZLIB_VERSION}.tar.gz"
fi

download_and_verify "$ZIG_URL" "$ZIG_TAR" "$ZIG_SHA256"
download_and_verify "$ZLIB_URL" "$ZLIB_TAR" "$ZLIB_SHA256"
download_and_verify "$LIBDRM_URL" "$DRM_TAR" "$LIBDRM_SHA256"
download_and_verify "$MESA_URL" "$MESA_TAR" "$MESA_SHA256"

if ! python3 -c "import mako" 2>/dev/null; then
    MS_TAR="$WORK_DIR/markupsafe-${MARKUPSAFE_VERSION}.tar.gz"
    MK_TAR="$WORK_DIR/mako-${MAKO_VERSION}.tar.gz"
    download_and_verify "$MARKUPSAFE_URL" "$MS_TAR" "$MARKUPSAFE_SHA256"
    download_and_verify "$MAKO_URL" "$MK_TAR" "$MAKO_SHA256"
    mkdir -p "$WORK_DIR/pydeps"
    extract_dir "$MS_TAR" "$WORK_DIR/pydeps/markupsafe"
    extract_dir "$MK_TAR" "$WORK_DIR/pydeps/mako"
    export PYTHONPATH="$WORK_DIR/pydeps/markupsafe/src:$WORK_DIR/pydeps/mako:${PYTHONPATH:-}"
fi

ZIG_DIR="$WORK_DIR/zig-${ZIG_VERSION}"
DRM_SRC="$WORK_DIR/libdrm-${LIBDRM_VERSION}"
MESA_SRC="$WORK_DIR/mesa-${MESA_VERSION}"
extract_dir "$ZIG_TAR" "$ZIG_DIR"
extract_dir "$DRM_TAR" "$DRM_SRC"
extract_dir "$MESA_TAR" "$MESA_SRC"

ZIG="$ZIG_DIR/zig"
OBJ_DIR="$WORK_DIR/obj"
STAGE_DIR="$WORK_DIR/stage"
rm -rf "$OBJ_DIR" "$STAGE_DIR" "$OUT_DIR"
mkdir -p "$OBJ_DIR/bin" "$STAGE_DIR/usr/lib/pkgconfig" "$STAGE_DIR/usr/include"

cat > "$OBJ_DIR/bin/zig-cc" <<EOF
#!/usr/bin/env python3
import os, sys
if "-Wl,--version" in sys.argv[1:]:
    print("LLD 19.1.0 (compatible with GNU linkers)")
    sys.exit(0)
args = []
i = 1
while i < len(sys.argv):
    a = sys.argv[i]
    if a == "-Wl,--version-script" and i + 1 < len(sys.argv):
        args.append("-Wl,--version-script=" + sys.argv[i + 1])
        i += 2
    elif a.startswith("-Wl,-rpath-link"):
        i += 2 if a == "-Wl,-rpath-link" and i + 1 < len(sys.argv) else 1
    else:
        args.append(a)
        i += 1
os.execv("$ZIG", ["zig", "cc", "-target", "x86_64-linux-musl"] + args)
EOF
cat > "$OBJ_DIR/bin/zig-cxx" <<EOF
#!/usr/bin/env python3
import os, sys
if "-Wl,--version" in sys.argv[1:]:
    print("LLD 19.1.0 (compatible with GNU linkers)")
    sys.exit(0)
args = []
i = 1
while i < len(sys.argv):
    a = sys.argv[i]
    if a == "-Wl,--version-script" and i + 1 < len(sys.argv):
        args.append("-Wl,--version-script=" + sys.argv[i + 1])
        i += 2
    elif a.startswith("-Wl,-rpath-link"):
        i += 2 if a == "-Wl,-rpath-link" and i + 1 < len(sys.argv) else 1
    else:
        args.append(a)
        i += 1
os.execv("$ZIG", ["zig", "c++", "-target", "x86_64-linux-musl"] + args)
EOF
cat > "$OBJ_DIR/bin/zig-ar" <<EOF
#!/bin/sh
exec "$ZIG" ar "\$@"
EOF
cat > "$OBJ_DIR/bin/zig-ranlib" <<EOF
#!/bin/sh
exec "$ZIG" ranlib "\$@"
EOF
cat > "$OBJ_DIR/bin/cross-pkg-config" <<EOF
#!/bin/sh
export PKG_CONFIG_SYSROOT_DIR="$STAGE_DIR"
export PKG_CONFIG_LIBDIR="$STAGE_DIR/usr/lib/pkgconfig:$STAGE_DIR/usr/share/pkgconfig"
unset PKG_CONFIG_PATH
exec pkg-config "\$@"
EOF
chmod +x "$OBJ_DIR/bin/"*
ln -sf "$(command -v strip)" "$OBJ_DIR/bin/zig-strip"

cat > "$OBJ_DIR/cross.txt" <<EOF
[binaries]
c = '$OBJ_DIR/bin/zig-cc'
cpp = '$OBJ_DIR/bin/zig-cxx'
ar = '$OBJ_DIR/bin/zig-ar'
ranlib = '$OBJ_DIR/bin/zig-ranlib'
strip = '$OBJ_DIR/bin/zig-strip'
pkg-config = '$OBJ_DIR/bin/cross-pkg-config'

[built-in options]
c_args = ['-O2', '-D_GNU_SOURCE', '-I$STAGE_DIR/usr/include']
cpp_args = ['-O2', '-D_GNU_SOURCE', '-I$STAGE_DIR/usr/include']
c_link_args = ['-L$STAGE_DIR/usr/lib', '-Wl,--build-id=sha1']
cpp_link_args = ['-L$STAGE_DIR/usr/lib', '-Wl,--build-id=sha1']

[host_machine]
system = 'linux'
cpu_family = 'x86_64'
cpu = 'x86_64'
endian = 'little'
EOF

echo "[2/5] Building shared zlib ${ZLIB_VERSION} for musl..."
mkdir -p "$OBJ_DIR/zlib"
tar -xf "$ZLIB_TAR" -C "$OBJ_DIR/zlib" --strip-components=1
(
    cd "$OBJ_DIR/zlib"
    CC="$OBJ_DIR/bin/zig-cc" AR="$OBJ_DIR/bin/zig-ar" RANLIB="$OBJ_DIR/bin/zig-ranlib" \
        CFLAGS="-O2 -fPIC" ./configure --prefix=/usr --shared >/dev/null
    make -j"$(nproc)" >/dev/null
    DESTDIR="$STAGE_DIR" make install >/dev/null
)
rm -f "$STAGE_DIR/usr/lib/libz.a"
strip --strip-unneeded "$STAGE_DIR/usr/lib/libz.so.${ZLIB_VERSION}"

echo "[3/5] Building libdrm ${LIBDRM_VERSION} for musl..."
meson setup "$OBJ_DIR/drm-build" "$DRM_SRC" \
    --cross-file "$OBJ_DIR/cross.txt" \
    --prefix=/usr \
    --libdir=lib \
    -Dbuildtype=release \
    -Dstrip=true \
    -Dintel=disabled \
    -Damdgpu=disabled \
    -Dradeon=disabled \
    -Dnouveau=disabled \
    -Dvmwgfx=disabled \
    -Domap=disabled \
    -Dexynos=disabled \
    -Dfreedreno=disabled \
    -Dtegra=disabled \
    -Dvc4=disabled \
    -Detnaviv=disabled \
    -Dcairo-tests=disabled \
    -Dman-pages=disabled \
    -Dvalgrind=disabled \
    -Dtests=false \
    -Dudev=false
ninja -C "$OBJ_DIR/drm-build" -j"$(nproc)" >/dev/null
DESTDIR="$STAGE_DIR" ninja -C "$OBJ_DIR/drm-build" install >/dev/null

echo "[4/5] Building Mesa ${MESA_VERSION} (EGL + GLES2 + GBM, virgl, no LLVM)..."
meson setup "$OBJ_DIR/mesa-build" "$MESA_SRC" \
    --cross-file "$OBJ_DIR/cross.txt" \
    --wrap-mode=nodownload \
    --prefix=/usr \
    --libdir=lib \
    -Dbuildtype=release \
    -Dstrip=true \
    -Dplatforms= \
    -Degl=enabled \
    -Dgbm=enabled \
    -Dgles1=disabled \
    -Dgles2=enabled \
    -Dopengl=false \
    -Dglx=disabled \
    -Dshared-glapi=enabled \
    -Dgallium-drivers=virgl \
    -Dvulkan-drivers= \
    -Dllvm=disabled \
    -Damd-use-llvm=false \
    -Ddraw-use-llvm=false \
    -Dxmlconfig=disabled \
    -Dexpat=disabled \
    -Dzlib=enabled \
    -Dzstd=disabled \
    -Dlibunwind=disabled \
    -Dlmsensors=disabled \
    -Dvalgrind=disabled \
    -Dglvnd=disabled \
    -Dtools=
ninja -C "$OBJ_DIR/mesa-build" -j"$(nproc)"
DESTDIR="$STAGE_DIR" ninja -C "$OBJ_DIR/mesa-build" install >/dev/null

echo "[5/5] Staging Mesa headers and libraries into $OUT_DIR..."
mkdir -p "$OUT_DIR"
cp -a "$STAGE_DIR/usr/include" "$OUT_DIR/include"
cp -a "$STAGE_DIR/usr/lib" "$OUT_DIR/lib"
rm -rf "$OBJ_DIR" "$STAGE_DIR"
echo "Done! Built Mesa ${MESA_VERSION} + libdrm ${LIBDRM_VERSION} in $OUT_DIR"
