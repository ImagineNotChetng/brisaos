#!/usr/bin/env bash
set -e

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
STAGE_DIR="/tmp/brisa-initramfs"

UTILS=(
    ls cat echo env mkdir rmdir rm cp mv touch ln chmod
    head tail grep wc ps kill free uptime df du mount umount
    dmesg uname date sleep clear lsmod lsinput loadkeys ip nslookup ping notify-send
)
SBIN_UTILS=(modprobe reboot poweroff)

mkdir -p "$BUILD_DIR"
bash "$PROJECT_ROOT/scripts/uapi-headers.sh"
bash "$PROJECT_ROOT/scripts/build-mbedtls.sh"
bash "$PROJECT_ROOT/scripts/build-text-deps.sh"
bash "$PROJECT_ROOT/scripts/build-image-libs.sh"
bash "$PROJECT_ROOT/scripts/build-wayland.sh"
bash "$PROJECT_ROOT/scripts/gen-wayland-protocols.sh"
bash "$PROJECT_ROOT/scripts/build-havoc.sh"
bash "$PROJECT_ROOT/scripts/build-mesa.sh"
bash "$PROJECT_ROOT/scripts/build-bash.sh"
UAPI=(-isystem "$BUILD_DIR/uapi")
MBEDTLS_INC=(-isystem "$BUILD_DIR/mbedtls/include")
MBEDTLS_LIBS=("$BUILD_DIR/mbedtls/lib/libmbedtls.a" "$BUILD_DIR/mbedtls/lib/libmbedx509.a" "$BUILD_DIR/mbedtls/lib/libmbedcrypto.a")
TEXT_INC=(-isystem "$BUILD_DIR/freetype/include" -isystem "$BUILD_DIR/harfbuzz/include")
TEXT_LIBS=("$BUILD_DIR/freetype/lib/libfreetype.a" "$BUILD_DIR/harfbuzz/lib/libharfbuzz.a")
IMAGE_INC=(-isystem "$BUILD_DIR/imagelibs/include")
IMAGE_LIBS=("$BUILD_DIR/imagelibs/lib/libplutosvg.a" "$BUILD_DIR/imagelibs/lib/libplutovg.a" "$BUILD_DIR/imagelibs/lib/libpng.a" "$BUILD_DIR/imagelibs/lib/libz.a" "$BUILD_DIR/imagelibs/lib/libjpeg.a")
WAYLAND_INC=(-isystem "$BUILD_DIR/wayland/include" -isystem "$BUILD_DIR/protocols")
MESA_INC=(-isystem "$BUILD_DIR/mesa/include")
WAYLAND_SERVER_LIBS=("$BUILD_DIR/protocols/libwl_protocols.a" "$BUILD_DIR/wayland/lib/libwayland-server.a" "$BUILD_DIR/wayland/lib/libffi.a")
WAYLAND_CLIENT_LIBS=("$BUILD_DIR/protocols/libwl_protocols.a" "$BUILD_DIR/wayland/lib/libwayland-client.a" "$BUILD_DIR/wayland/lib/libffi.a")
XKB_LIBS=("$BUILD_DIR/xkbcommon/lib/libxkbcommon.a")
CXXFLAGS=(-std=c++17 -fno-exceptions -fno-rtti -nostdinc++ -Wall -Wextra -Werror -O2 -ffunction-sections -fdata-sections)

echo "[1/4] Compiling init and devd..."
musl-gcc -static -Wall -Wextra -Werror -O2 "${UAPI[@]}" -I"$PROJECT_ROOT/init" \
    "$PROJECT_ROOT/init/init.c" "$PROJECT_ROOT/init/service.c" "$PROJECT_ROOT/init/rootdev.c" \
    "$PROJECT_ROOT/init/fstab.c" "$PROJECT_ROOT/init/persistlog.c" "$PROJECT_ROOT/init/zram.c" \
    "$PROJECT_ROOT/init/rtc.c" -o "$BUILD_DIR/init"
musl-gcc -static -Wall -Wextra -Werror -O2 "${UAPI[@]}" -I"$PROJECT_ROOT/init" -I"$PROJECT_ROOT/src/devd" \
    "$PROJECT_ROOT/src/devd/devd.c" "$PROJECT_ROOT/src/devd/uevent.c" "$PROJECT_ROOT/src/devd/rules.c" \
    "$PROJECT_ROOT/src/devd/blkprobe.c" "$PROJECT_ROOT/init/rootdev.c" -o "$BUILD_DIR/devd"
musl-gcc -static -Wall -Wextra -Werror -O2 "${UAPI[@]}" -I"$PROJECT_ROOT/src/net" \
    "$PROJECT_ROOT/src/net/dhcpc.c" "$PROJECT_ROOT/src/net/dhcp.c" "$PROJECT_ROOT/src/net/nl.c" -o "$BUILD_DIR/dhcpc"
musl-gcc -static -Wall -Wextra -Werror -O2 "${UAPI[@]}" -I"$PROJECT_ROOT/src/net" \
    "$PROJECT_ROOT/src/net/netd.c" "$PROJECT_ROOT/src/net/netstate.c" "$PROJECT_ROOT/src/net/nl.c" -o "$BUILD_DIR/netd"
musl-gcc -static -Wall -Wextra -Werror -O2 "${UAPI[@]}" -I"$PROJECT_ROOT/src/net" \
    "$PROJECT_ROOT/src/net/netctl.c" -o "$BUILD_DIR/netctl"
musl-gcc -static -Wall -Wextra -Werror -O2 "${UAPI[@]}" -I"$PROJECT_ROOT/src/net" \
    "$PROJECT_ROOT/src/net/fwctl.c" "$PROJECT_ROOT/src/net/fwrule.c" -o "$BUILD_DIR/fwctl"
musl-gcc -static -Wall -Wextra -Werror -O2 "${UAPI[@]}" -I"$PROJECT_ROOT/src/gfx" \
    "$PROJECT_ROOT/src/gfx/drmtest.c" "$PROJECT_ROOT/src/gfx/drm.c" -o "$BUILD_DIR/drmtest"
musl-gcc -static -Wall -Wextra -Werror -O2 "${UAPI[@]}" -I"$PROJECT_ROOT/src/utils" -I"$PROJECT_ROOT/src/gfx" \
    "$PROJECT_ROOT/src/gfx/inputtest.c" "$PROJECT_ROOT/src/gfx/input.c" "$PROJECT_ROOT/src/gfx/keymap.c" \
    -o "$BUILD_DIR/inputtest"
musl-gcc -Wall -Wextra -Werror -O2 -ffunction-sections -fdata-sections "${UAPI[@]}" -I"$PROJECT_ROOT/src/gfx" \
    -c "$PROJECT_ROOT/src/gfx/drm.c" -o "$BUILD_DIR/gfx_drm.o"
musl-gcc -Wall -Wextra -Werror -O2 -ffunction-sections -fdata-sections "${UAPI[@]}" -I"$PROJECT_ROOT/src/utils" -I"$PROJECT_ROOT/src/gfx" \
    -c "$PROJECT_ROOT/src/gfx/input.c" -o "$BUILD_DIR/gfx_input.o"
musl-gcc -Wall -Wextra -Werror -O2 -ffunction-sections -fdata-sections "${UAPI[@]}" -I"$PROJECT_ROOT/src/gfx" \
    -c "$PROJECT_ROOT/src/gfx/keymap.c" -o "$BUILD_DIR/gfx_keymap.o"
REALGCC=g++ musl-gcc -static "${CXXFLAGS[@]}" -Wl,--gc-sections "${UAPI[@]}" "${TEXT_INC[@]}" -I"$PROJECT_ROOT/src/gfx" \
    "$PROJECT_ROOT/src/gfx/gfxdemo.cpp" "$PROJECT_ROOT/src/gfx/demo_scene.cpp" \
    "$PROJECT_ROOT/src/gfx/canvas.cpp" "$PROJECT_ROOT/src/gfx/text.cpp" "$PROJECT_ROOT/src/gfx/cursor.cpp" \
    "$BUILD_DIR/gfx_drm.o" "$BUILD_DIR/gfx_input.o" "$BUILD_DIR/gfx_keymap.o" \
    "${TEXT_LIBS[@]}" -lm -o "$BUILD_DIR/gfxdemo"
COMP_OBJ_DIR="$BUILD_DIR/comp_obj"
rm -rf "$COMP_OBJ_DIR"
mkdir -p "$COMP_OBJ_DIR"
COMP_OBJS=()
for src in \
    "$PROJECT_ROOT/src/compositor/main.cpp" \
    "$PROJECT_ROOT/src/compositor/compositor.cpp" \
    "$PROJECT_ROOT/src/compositor/respawn.cpp" \
    "$PROJECT_ROOT/src/compositor/vt.cpp" \
    "$PROJECT_ROOT/src/compositor/xdg_wm.cpp" \
    "$PROJECT_ROOT/src/compositor/layer_shell.cpp" \
    "$PROJECT_ROOT/src/compositor/shell_proto.cpp" \
    "$PROJECT_ROOT/src/compositor/session_lock.cpp" \
    "$PROJECT_ROOT/src/compositor/workspace.cpp" \
    "$PROJECT_ROOT/src/compositor/decoration.cpp" \
    "$PROJECT_ROOT/src/compositor/snap.cpp" \
    "$PROJECT_ROOT/src/compositor/output.cpp" \
    "$PROJECT_ROOT/src/compositor/drm_output.cpp" \
    "$PROJECT_ROOT/src/compositor/gbm_output.cpp" \
    "$PROJECT_ROOT/src/compositor/region.cpp" \
    "$PROJECT_ROOT/src/compositor/xkb_keymap.cpp" \
    "$PROJECT_ROOT/src/gfx/canvas.cpp" \
    "$PROJECT_ROOT/src/gfx/text.cpp" \
    "$PROJECT_ROOT/src/gfx/cursor.cpp"; do
    obj="$COMP_OBJ_DIR/$(basename "${src%.cpp}").o"
    REALGCC=g++ musl-gcc "${CXXFLAGS[@]}" "${UAPI[@]}" "${TEXT_INC[@]}" "${WAYLAND_INC[@]}" \
        "${MESA_INC[@]}" -I"$PROJECT_ROOT/src/gfx" -I"$PROJECT_ROOT/src/compositor" \
        -c "$src" -o "$obj"
    COMP_OBJS+=("$obj")
done
musl-gcc -no-pie -Wl,-rpath,/lib -Wl,--gc-sections \
    "${COMP_OBJS[@]}" \
    "$BUILD_DIR/gfx_drm.o" "$BUILD_DIR/gfx_input.o" "$BUILD_DIR/gfx_keymap.o" \
    "${WAYLAND_SERVER_LIBS[@]}" "${TEXT_LIBS[@]}" -lm -o "$BUILD_DIR/compositor"

UI_OBJ_DIR="$BUILD_DIR/ui_obj"
rm -rf "$UI_OBJ_DIR" "$BUILD_DIR/libui.a"
mkdir -p "$UI_OBJ_DIR"
UI_OBJS=()
for src in \
    "$PROJECT_ROOT/src/ui/base.cpp" \
    "$PROJECT_ROOT/src/ui/loop.cpp" \
    "$PROJECT_ROOT/src/ui/app.cpp" \
    "$PROJECT_ROOT/src/ui/widget.cpp" \
    "$PROJECT_ROOT/src/ui/layout.cpp" \
    "$PROJECT_ROOT/src/ui/font_manager.cpp" \
    "$PROJECT_ROOT/src/ui/text_edit.cpp" \
    "$PROJECT_ROOT/src/ui/theme.cpp" \
    "$PROJECT_ROOT/src/ui/icons.cpp" \
    "$PROJECT_ROOT/src/ui/animation.cpp" \
    "$PROJECT_ROOT/src/ui/a11y.cpp" \
    "$PROJECT_ROOT/src/ui/i18n.cpp" \
    "$PROJECT_ROOT/src/ui/widgets_basic.cpp" \
    "$PROJECT_ROOT/src/ui/widgets_views.cpp" \
    "$PROJECT_ROOT/src/ui/widgets_overlay.cpp"; do
    obj="$UI_OBJ_DIR/$(basename "${src%.cpp}").o"
    REALGCC=g++ musl-gcc "${CXXFLAGS[@]}" "${UAPI[@]}" "${TEXT_INC[@]}" "${WAYLAND_INC[@]}" \
        -isystem "$BUILD_DIR/xkbcommon/include" -I"$PROJECT_ROOT/src/gfx" -I"$PROJECT_ROOT/src/ui" \
        -c "$src" -o "$obj"
    UI_OBJS+=("$obj")
done
ar rcs "$BUILD_DIR/libui.a" "${UI_OBJS[@]}"
REALGCC=g++ musl-gcc -static "${CXXFLAGS[@]}" -Wl,--gc-sections "${UAPI[@]}" "${TEXT_INC[@]}" "${IMAGE_INC[@]}" \
    -I"$PROJECT_ROOT/src/gfx" -I"$PROJECT_ROOT/src/ui" \
    "$PROJECT_ROOT/src/ui/ui_gallery.cpp" "$BUILD_DIR/libui.a" \
    "$COMP_OBJ_DIR/canvas.o" "$COMP_OBJ_DIR/text.o" "$PROJECT_ROOT/src/gfx/image.cpp" \
    "${WAYLAND_CLIENT_LIBS[@]}" "${XKB_LIBS[@]}" "${TEXT_LIBS[@]}" "${IMAGE_LIBS[@]}" -lm \
    -o "$BUILD_DIR/ui-gallery"

DESKTOP_OBJ_DIR="$BUILD_DIR/desktop_obj"
rm -rf "$DESKTOP_OBJ_DIR"
mkdir -p "$DESKTOP_OBJ_DIR"
DESKTOP_OBJS=()
for src in \
    "$PROJECT_ROOT/src/desktop/wallpaper.cpp" \
    "$PROJECT_ROOT/src/desktop/desktop_view.cpp" \
    "$PROJECT_ROOT/src/desktop/shell_client.cpp" \
    "$PROJECT_ROOT/src/desktop/taskbar.cpp" \
    "$PROJECT_ROOT/src/desktop/start_menu.cpp" \
    "$PROJECT_ROOT/src/desktop/app_registry.cpp" \
    "$PROJECT_ROOT/src/desktop/alt_tab.cpp" \
    "$PROJECT_ROOT/src/desktop/snap_layouts.cpp" \
    "$PROJECT_ROOT/src/desktop/notify_store.cpp" \
    "$PROJECT_ROOT/src/desktop/notify_ui.cpp" \
    "$PROJECT_ROOT/src/desktop/sys_controls.cpp" \
    "$PROJECT_ROOT/src/desktop/quick_settings.cpp" \
    "$PROJECT_ROOT/src/desktop/auth.cpp" \
    "$PROJECT_ROOT/src/desktop/lock_screen.cpp" \
    "$PROJECT_ROOT/src/desktop/task_view.cpp" \
    "$PROJECT_ROOT/src/desktop/live_sync.cpp" \
    "$PROJECT_ROOT/src/desktop/main.cpp"; do
    obj="$DESKTOP_OBJ_DIR/$(basename "${src%.cpp}").o"
    REALGCC=g++ musl-gcc "${CXXFLAGS[@]}" "${UAPI[@]}" "${TEXT_INC[@]}" "${IMAGE_INC[@]}" \
        "${WAYLAND_INC[@]}" -isystem "$BUILD_DIR/xkbcommon/include" \
        -I"$PROJECT_ROOT/src/gfx" -I"$PROJECT_ROOT/src/ui" -I"$PROJECT_ROOT/src/desktop" \
        -c "$src" -o "$obj"
    DESKTOP_OBJS+=("$obj")
done
REALGCC=g++ musl-gcc -static "${CXXFLAGS[@]}" -Wl,--gc-sections "${IMAGE_INC[@]}" -I"$PROJECT_ROOT/src/gfx" \
    "${DESKTOP_OBJS[@]}" "$BUILD_DIR/libui.a" \
    "$COMP_OBJ_DIR/canvas.o" "$COMP_OBJ_DIR/text.o" "$PROJECT_ROOT/src/gfx/image.cpp" \
    "${WAYLAND_CLIENT_LIBS[@]}" "${XKB_LIBS[@]}" "${TEXT_LIBS[@]}" "${IMAGE_LIBS[@]}" -lm \
    -o "$BUILD_DIR/desktop-shell"

bash "$PROJECT_ROOT/scripts/build-apps.sh" build

echo "[2/4] Compiling $((${#UTILS[@]} + ${#SBIN_UTILS[@]})) core utilities..."
for util in "${UTILS[@]}" "${SBIN_UTILS[@]}"; do
    musl-gcc -static -Wall -Wextra -Werror -O2 "${UAPI[@]}" "$PROJECT_ROOT/src/utils/$util.c" -o "$BUILD_DIR/$util"
done
musl-gcc -static -Wall -Wextra -Werror -O2 "${MBEDTLS_INC[@]}" -I"$PROJECT_ROOT/src/net" \
    "$PROJECT_ROOT/src/utils/fetch.c" "$PROJECT_ROOT/src/net/http.c" "${MBEDTLS_LIBS[@]}" -o "$BUILD_DIR/fetch"

echo "[3/4] Preparing minimal root filesystem..."
rm -rf "$STAGE_DIR"
mkdir -p "$STAGE_DIR"/{bin,boot/efi,dev,etc/services.d,home,lib,media,mnt,proc,root,run,sbin,sys,tmp,usr,var/log,var/tmp}
chmod 0700 "$STAGE_DIR/root"
chmod 1777 "$STAGE_DIR/tmp" "$STAGE_DIR/var/tmp"
ln -s ../bin "$STAGE_DIR/usr/bin"
ln -s ../sbin "$STAGE_DIR/usr/sbin"
ln -s ../lib "$STAGE_DIR/usr/lib"
MUSL_LIBC="/usr/lib/x86_64-linux-musl/libc.so"
if [ ! -f "$MUSL_LIBC" ]; then
    MUSL_LIBC="/lib/ld-musl-x86_64.so.1"
fi
cp -L "$MUSL_LIBC" "$STAGE_DIR/lib/ld-musl-x86_64.so.1"
chmod 0755 "$STAGE_DIR/lib/ld-musl-x86_64.so.1"
ln -s ld-musl-x86_64.so.1 "$STAGE_DIR/lib/libc.so"
cp -a "$BUILD_DIR/mesa/lib"/libz.so* "$BUILD_DIR/mesa/lib"/libdrm.so* \
    "$BUILD_DIR/mesa/lib"/libgbm.so* "$BUILD_DIR/mesa/lib"/libEGL.so* \
    "$BUILD_DIR/mesa/lib"/libGLESv2.so* "$BUILD_DIR/mesa/lib"/libgallium-*.so \
    "$BUILD_DIR/mesa/lib/gbm" "$STAGE_DIR/lib/"
cp "$BUILD_DIR/init" "$STAGE_DIR/init"
cp "$BUILD_DIR/bash/bash" "$STAGE_DIR/bin/bash"
chmod 0755 "$STAGE_DIR/init" "$STAGE_DIR/bin/bash"
ln -s bash "$STAGE_DIR/bin/sh"
cp "$BUILD_DIR/devd" "$STAGE_DIR/sbin/devd"
chmod 0755 "$STAGE_DIR/sbin/devd"
cp "$BUILD_DIR/dhcpc" "$STAGE_DIR/sbin/dhcpc"
chmod 0755 "$STAGE_DIR/sbin/dhcpc"
cp "$BUILD_DIR/netd" "$STAGE_DIR/sbin/netd"
chmod 0755 "$STAGE_DIR/sbin/netd"
cp "$BUILD_DIR/fwctl" "$STAGE_DIR/sbin/fwctl"
chmod 0755 "$STAGE_DIR/sbin/fwctl"
cp /sbin/e2fsck.static "$STAGE_DIR/sbin/e2fsck"
chmod 0755 "$STAGE_DIR/sbin/e2fsck"
ln -s e2fsck "$STAGE_DIR/sbin/fsck.ext4"
ln -s /proc/mounts "$STAGE_DIR/etc/mtab"
ln -s /run/resolv.conf "$STAGE_DIR/etc/resolv.conf"
for util in "${UTILS[@]}" fetch netctl drmtest inputtest gfxdemo compositor havoc ui-gallery desktop-shell; do
    cp "$BUILD_DIR/$util" "$STAGE_DIR/bin/$util"
    chmod 0755 "$STAGE_DIR/bin/$util"
done
for util in "${SBIN_UTILS[@]}"; do
    cp "$BUILD_DIR/$util" "$STAGE_DIR/sbin/$util"
    chmod 0755 "$STAGE_DIR/sbin/$util"
done
cp "$PROJECT_ROOT/etc/hostname" "$STAGE_DIR/etc/hostname"
cp "$PROJECT_ROOT/etc/hosts" "$STAGE_DIR/etc/hosts"
cp "$PROJECT_ROOT/etc/fstab" "$STAGE_DIR/etc/fstab"
cp "$PROJECT_ROOT/etc/devd.rules" "$STAGE_DIR/etc/devd.rules"
cp "$PROJECT_ROOT/etc/bash.bashrc" "$STAGE_DIR/etc/bash.bashrc"
chmod 0644 "$STAGE_DIR/etc/bash.bashrc"
mkdir -p "$STAGE_DIR/usr/share/licenses/bash"
cp "$BUILD_DIR/bash/COPYING" "$STAGE_DIR/usr/share/licenses/bash/COPYING"
chmod 0644 "$STAGE_DIR/usr/share/licenses/bash/COPYING"
bash "$PROJECT_ROOT/scripts/install-zoneinfo.sh" "$STAGE_DIR"
if [ -f /etc/ssl/certs/ca-certificates.crt ]; then
    mkdir -p "$STAGE_DIR/etc/ssl/certs"
    cp /etc/ssl/certs/ca-certificates.crt "$STAGE_DIR/etc/ssl/certs/ca-certificates.crt"
    chmod 0644 "$STAGE_DIR/etc/ssl/certs/ca-certificates.crt"
fi
mkdir -p "$STAGE_DIR/usr/share/keymaps"
cp "$PROJECT_ROOT/share/keymaps/"*.map "$STAGE_DIR/usr/share/keymaps/"
cp "$PROJECT_ROOT/etc/keymap" "$STAGE_DIR/etc/keymap"
chmod 0644 "$STAGE_DIR/usr/share/keymaps/"*.map "$STAGE_DIR/etc/keymap"
mkdir -p "$STAGE_DIR/usr/share/fonts"
cp "$BUILD_DIR/fonts/"* "$STAGE_DIR/usr/share/fonts/"
chmod 0644 "$STAGE_DIR/usr/share/fonts/"*
mkdir -p "$STAGE_DIR/usr/share/icons"
cp "$PROJECT_ROOT/share/icons/"*.png "$PROJECT_ROOT/share/icons/LICENSE.txt" "$STAGE_DIR/usr/share/icons/"
chmod 0644 "$STAGE_DIR/usr/share/icons/"*
mkdir -p "$STAGE_DIR/usr/share/locale"
cp "$PROJECT_ROOT/share/locale/"*.lang "$STAGE_DIR/usr/share/locale/"
chmod 0644 "$STAGE_DIR/usr/share/locale/"*
mkdir -p "$STAGE_DIR/usr/share/wallpapers"
cp "$PROJECT_ROOT/share/wallpapers/"*.svg "$PROJECT_ROOT/share/wallpapers/LICENSE.txt" "$STAGE_DIR/usr/share/wallpapers/"
chmod 0644 "$STAGE_DIR/usr/share/wallpapers/"*
mkdir -p "$STAGE_DIR/usr/share/apps"
cp "$PROJECT_ROOT/share/apps/"*.app "$STAGE_DIR/usr/share/apps/"
chmod 0644 "$STAGE_DIR/usr/share/apps/"*
bash "$PROJECT_ROOT/scripts/build-apps.sh" install "$STAGE_DIR"
# Kernel modules: the tree plus the text indexes modprobe reads (built by `make kernel`).
if [ -d "$BUILD_DIR/modules" ]; then
    for kdir in "$BUILD_DIR/modules"/*; do
        release="$(basename "$kdir")"
        mkdir -p "$STAGE_DIR/lib/modules/$release"
        cp -r "$kdir/kernel" "$STAGE_DIR/lib/modules/$release/"
        cp "$kdir/modules.dep" "$kdir/modules.alias" "$kdir/modules.builtin" "$STAGE_DIR/lib/modules/$release/"
    done
else
    echo "[WARN] $BUILD_DIR/modules missing: run 'make kernel' to include kernel modules" >&2
fi

cp "$PROJECT_ROOT/etc/services.d/"*.conf "$STAGE_DIR/etc/services.d/"
chmod 0644 "$STAGE_DIR/etc/hostname" "$STAGE_DIR/etc/hosts" "$STAGE_DIR/etc/fstab" "$STAGE_DIR/etc/devd.rules" "$STAGE_DIR/etc/services.d/"*.conf

echo "[4/4] Packaging initramfs.cpio.gz..."
(cd "$STAGE_DIR" && find . -print0 | cpio --null -ov --format=newc | gzip -9 > "$BUILD_DIR/initramfs.cpio.gz")

echo "Done! Created: $BUILD_DIR/initramfs.cpio.gz"
