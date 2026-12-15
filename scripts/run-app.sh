#!/usr/bin/env bash
# Incrementally builds and runs a BrisaOS Wayland UI app directly on the host
# desktop (WSLg / Linux Wayland) without rebuilding initramfs or booting QEMU.
#
# Usage:
#   run-app.sh --list
#   run-app.sh [--build-only] [--no-build] <app> [app-args...]
#
# Examples:
#   run-app.sh explorer
#   run-app.sh explorer --theme dark --lang es /tmp
#   run-app.sh terminal
#   run-app.sh ui-gallery --theme dark
set -euo pipefail

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"

CXXFLAGS=(-std=c++17 -fno-exceptions -fno-rtti -nostdinc++ -Wall -Wextra -Werror -O2 -ffunction-sections -fdata-sections)
UAPI=(-isystem "$BUILD_DIR/uapi")
TEXT_INC=(-isystem "$BUILD_DIR/freetype/include" -isystem "$BUILD_DIR/harfbuzz/include")
TEXT_LIBS=("$BUILD_DIR/freetype/lib/libfreetype.a" "$BUILD_DIR/harfbuzz/lib/libharfbuzz.a")
IMAGE_INC=(-isystem "$BUILD_DIR/imagelibs/include")
IMAGE_LIBS=("$BUILD_DIR/imagelibs/lib/libplutosvg.a" "$BUILD_DIR/imagelibs/lib/libplutovg.a" "$BUILD_DIR/imagelibs/lib/libpng.a" "$BUILD_DIR/imagelibs/lib/libz.a" "$BUILD_DIR/imagelibs/lib/libjpeg.a")
WAYLAND_INC=(-isystem "$BUILD_DIR/wayland/include" -isystem "$BUILD_DIR/protocols")
WAYLAND_CLIENT_LIBS=("$BUILD_DIR/protocols/libwl_protocols.a" "$BUILD_DIR/wayland/lib/libwayland-client.a" "$BUILD_DIR/wayland/lib/libffi.a")
XKB_INC=(-isystem "$BUILD_DIR/xkbcommon/include")
XKB_LIBS=("$BUILD_DIR/xkbcommon/lib/libxkbcommon.a")

usage() {
    cat <<'EOF'
Usage: run-app.sh [--list] [--build-only] [--no-build] <app> [app-args...]

Runs a BrisaOS Wayland application directly on the host Wayland compositor
(e.g. WSLg on Windows 11 or a Linux desktop) without booting QEMU.

Options:
  --list         List available built-in and discovered apps
  --build-only   Incrementally compile libui.a and <app>, then exit
  --no-build     Skip compilation and run the existing binary under build/
  -h, --help     Show this help message
EOF
}

list_apps() {
    local app prebuilt seen=" ui-gallery desktop-shell havoc "
    echo "ui-gallery"
    echo "desktop-shell"
    echo "havoc"
    while IFS= read -r app; do
        [ -n "$app" ] || continue
        case "$seen" in
            *" $app "*) ;;
            *)
                echo "$app"
                seen+="$app "
                ;;
        esac
    done < <(bash "$PROJECT_ROOT/scripts/build-apps.sh" list)
    if [ -d "$BUILD_DIR/apps" ]; then
        for prebuilt in "$BUILD_DIR/apps"/*; do
            [ -d "$prebuilt" ] || continue
            app="$(basename "$prebuilt")"
            case "$seen" in
                *" $app "*) ;;
                *)
                    if bash "$PROJECT_ROOT/scripts/build-apps.sh" bin "$app" >/dev/null 2>&1; then
                        echo "$app"
                        seen+="$app "
                    fi
                    ;;
            esac
        done
    fi
}

# Returns 0 if target is missing or older than any listed prerequisite.
needs_rebuild() {
    local target="$1"
    shift
    if [ ! -f "$target" ]; then
        return 0
    fi
    local dep
    for dep in "$@"; do
        if [ -e "$dep" ] && [ "$dep" -nt "$target" ]; then
            return 0
        fi
    done
    return 1
}

ensure_client_deps() {
    if [ -f "$BUILD_DIR/uapi/linux/input-event-codes.h" ] && \
       [ -f "$BUILD_DIR/freetype/lib/libfreetype.a" ] && \
       [ -f "$BUILD_DIR/harfbuzz/lib/libharfbuzz.a" ] && \
       [ -f "$BUILD_DIR/imagelibs/lib/libplutosvg.a" ] && \
       [ -f "$BUILD_DIR/wayland/lib/libwayland-client.a" ] && \
       [ -f "$BUILD_DIR/xkbcommon/lib/libxkbcommon.a" ] && \
       [ -f "$BUILD_DIR/protocols/libwl_protocols.a" ]; then
        return 0
    fi
    mkdir -p "$BUILD_DIR"
    bash "$PROJECT_ROOT/scripts/uapi-headers.sh"
    bash "$PROJECT_ROOT/scripts/build-text-deps.sh"
    bash "$PROJECT_ROOT/scripts/build-image-libs.sh"
    bash "$PROJECT_ROOT/scripts/build-wayland.sh"
    bash "$PROJECT_ROOT/scripts/gen-wayland-protocols.sh"
    bash "$PROJECT_ROOT/scripts/build-havoc.sh" # also provides libxkbcommon
}

build_libui() {
    ensure_client_deps
    local obj_dir="$BUILD_DIR/ui_obj"
    mkdir -p "$obj_dir"

    local headers=(
        "$PROJECT_ROOT"/src/gfx/*.hpp
        "$PROJECT_ROOT"/src/gfx/*.h
        "$PROJECT_ROOT"/src/ui/*.hpp
    )
    local ui_srcs=(
        "$PROJECT_ROOT/src/ui/base.cpp"
        "$PROJECT_ROOT/src/ui/loop.cpp"
        "$PROJECT_ROOT/src/ui/app.cpp"
        "$PROJECT_ROOT/src/ui/widget.cpp"
        "$PROJECT_ROOT/src/ui/layout.cpp"
        "$PROJECT_ROOT/src/ui/font_manager.cpp"
        "$PROJECT_ROOT/src/ui/text_edit.cpp"
        "$PROJECT_ROOT/src/ui/theme.cpp"
        "$PROJECT_ROOT/src/ui/icons.cpp"
        "$PROJECT_ROOT/src/ui/animation.cpp"
        "$PROJECT_ROOT/src/ui/a11y.cpp"
        "$PROJECT_ROOT/src/ui/i18n.cpp"
        "$PROJECT_ROOT/src/ui/widgets_basic.cpp"
        "$PROJECT_ROOT/src/ui/widgets_views.cpp"
        "$PROJECT_ROOT/src/ui/widgets_overlay.cpp"
    )
    local ui_objs=()
    local rebuilt=0
    local src obj
    for src in "${ui_srcs[@]}"; do
        obj="$obj_dir/$(basename "${src%.cpp}").o"
        if needs_rebuild "$obj" "$src" "${headers[@]}"; then
            echo "[UI] Compiling $(basename "$src")..."
            REALGCC=g++ musl-gcc "${CXXFLAGS[@]}" "${UAPI[@]}" "${TEXT_INC[@]}" "${WAYLAND_INC[@]}" \
                "${XKB_INC[@]}" -I"$PROJECT_ROOT/src/gfx" -I"$PROJECT_ROOT/src/ui" \
                -c "$src" -o "$obj"
            rebuilt=1
        fi
        ui_objs+=("$obj")
    done

    if [ "$rebuilt" -eq 1 ] || needs_rebuild "$BUILD_DIR/libui.a" "${ui_objs[@]}"; then
        echo "[UI] Archiving build/libui.a..."
        rm -f "$BUILD_DIR/libui.a"
        ar rcs "$BUILD_DIR/libui.a" "${ui_objs[@]}"
    fi
}

build_gfx_client_objs() {
    local obj_dir="$BUILD_DIR/ui_obj"
    mkdir -p "$obj_dir"
    local gfx_headers=("$PROJECT_ROOT"/src/gfx/*.hpp "$PROJECT_ROOT"/src/gfx/*.h)

    if needs_rebuild "$obj_dir/gfx_canvas.o" "$PROJECT_ROOT/src/gfx/canvas.cpp" "${gfx_headers[@]}"; then
        REALGCC=g++ musl-gcc "${CXXFLAGS[@]}" -I"$PROJECT_ROOT/src/gfx" \
            -c "$PROJECT_ROOT/src/gfx/canvas.cpp" -o "$obj_dir/gfx_canvas.o"
    fi
    if needs_rebuild "$obj_dir/gfx_text.o" "$PROJECT_ROOT/src/gfx/text.cpp" "${gfx_headers[@]}"; then
        REALGCC=g++ musl-gcc "${CXXFLAGS[@]}" "${TEXT_INC[@]}" -I"$PROJECT_ROOT/src/gfx" \
            -c "$PROJECT_ROOT/src/gfx/text.cpp" -o "$obj_dir/gfx_text.o"
    fi
    if needs_rebuild "$obj_dir/gfx_image.o" "$PROJECT_ROOT/src/gfx/image.cpp" "${gfx_headers[@]}"; then
        REALGCC=g++ musl-gcc "${CXXFLAGS[@]}" "${IMAGE_INC[@]}" -I"$PROJECT_ROOT/src/gfx" \
            -c "$PROJECT_ROOT/src/gfx/image.cpp" -o "$obj_dir/gfx_image.o"
    fi
}

build_ui_gallery() {
    build_libui
    build_gfx_client_objs
    local obj_dir="$BUILD_DIR/ui_obj"
    local headers=("$PROJECT_ROOT"/src/gfx/*.hpp "$PROJECT_ROOT"/src/ui/*.hpp)
    local out="$BUILD_DIR/ui-gallery"
    if needs_rebuild "$out" "$PROJECT_ROOT/src/ui/ui_gallery.cpp" "$BUILD_DIR/libui.a" \
        "$obj_dir/gfx_canvas.o" "$obj_dir/gfx_text.o" "$obj_dir/gfx_image.o" "${headers[@]}"; then
        echo "[APP] Building ui-gallery..."
        REALGCC=g++ musl-gcc -static "${CXXFLAGS[@]}" -Wl,--gc-sections "${UAPI[@]}" \
            "${TEXT_INC[@]}" "${IMAGE_INC[@]}" -I"$PROJECT_ROOT/src/gfx" -I"$PROJECT_ROOT/src/ui" \
            "$PROJECT_ROOT/src/ui/ui_gallery.cpp" "$BUILD_DIR/libui.a" \
            "$obj_dir/gfx_canvas.o" "$obj_dir/gfx_text.o" "$obj_dir/gfx_image.o" \
            "${WAYLAND_CLIENT_LIBS[@]}" "${XKB_LIBS[@]}" "${TEXT_LIBS[@]}" "${IMAGE_LIBS[@]}" -lm \
            -o "$out"
    fi
}

build_desktop_shell() {
    build_libui
    build_gfx_client_objs
    local obj_dir="$BUILD_DIR/desktop_obj"
    local ui_obj="$BUILD_DIR/ui_obj"
    mkdir -p "$obj_dir"
    local headers=(
        "$PROJECT_ROOT"/src/gfx/*.hpp
        "$PROJECT_ROOT"/src/ui/*.hpp
        "$PROJECT_ROOT"/src/desktop/*.hpp
    )
    local desktop_srcs=(
        "$PROJECT_ROOT/src/desktop/wallpaper.cpp"
        "$PROJECT_ROOT/src/desktop/desktop_view.cpp"
        "$PROJECT_ROOT/src/desktop/shell_client.cpp"
        "$PROJECT_ROOT/src/desktop/taskbar.cpp"
        "$PROJECT_ROOT/src/desktop/start_menu.cpp"
        "$PROJECT_ROOT/src/desktop/app_registry.cpp"
        "$PROJECT_ROOT/src/desktop/alt_tab.cpp"
        "$PROJECT_ROOT/src/desktop/snap_layouts.cpp"
        "$PROJECT_ROOT/src/desktop/notify_store.cpp"
        "$PROJECT_ROOT/src/desktop/notify_ui.cpp"
        "$PROJECT_ROOT/src/desktop/sys_controls.cpp"
        "$PROJECT_ROOT/src/desktop/quick_settings.cpp"
        "$PROJECT_ROOT/src/desktop/auth.cpp"
        "$PROJECT_ROOT/src/desktop/lock_screen.cpp"
        "$PROJECT_ROOT/src/desktop/task_view.cpp"
        "$PROJECT_ROOT/src/desktop/live_sync.cpp"
        "$PROJECT_ROOT/src/desktop/main.cpp"
    )
    local desktop_objs=()
    local rebuilt=0
    local src obj
    for src in "${desktop_srcs[@]}"; do
        obj="$obj_dir/$(basename "${src%.cpp}").o"
        if needs_rebuild "$obj" "$src" "${headers[@]}"; then
            echo "[DESKTOP] Compiling $(basename "$src")..."
            REALGCC=g++ musl-gcc "${CXXFLAGS[@]}" "${UAPI[@]}" "${TEXT_INC[@]}" "${IMAGE_INC[@]}" \
                "${WAYLAND_INC[@]}" "${XKB_INC[@]}" \
                -I"$PROJECT_ROOT/src/gfx" -I"$PROJECT_ROOT/src/ui" -I"$PROJECT_ROOT/src/desktop" \
                -c "$src" -o "$obj"
            rebuilt=1
        fi
        desktop_objs+=("$obj")
    done
    local out="$BUILD_DIR/desktop-shell"
    if [ "$rebuilt" -eq 1 ] || needs_rebuild "$out" "$BUILD_DIR/libui.a" \
        "$ui_obj/gfx_canvas.o" "$ui_obj/gfx_text.o" "$ui_obj/gfx_image.o" "${desktop_objs[@]}"; then
        echo "[APP] Linking desktop-shell..."
        REALGCC=g++ musl-gcc -static "${CXXFLAGS[@]}" -Wl,--gc-sections \
            "${desktop_objs[@]}" "$BUILD_DIR/libui.a" \
            "$ui_obj/gfx_canvas.o" "$ui_obj/gfx_text.o" "$ui_obj/gfx_image.o" \
            "${WAYLAND_CLIENT_LIBS[@]}" "${XKB_LIBS[@]}" "${TEXT_LIBS[@]}" "${IMAGE_LIBS[@]}" -lm \
            -o "$out"
    fi
}

setup_wayland_env() {
    if [ -n "${WAYLAND_DISPLAY:-}" ] && [[ "$WAYLAND_DISPLAY" == /* ]] && [ -S "$WAYLAND_DISPLAY" ]; then
        return 0
    fi
    local wl_name="${WAYLAND_DISPLAY:-wayland-0}"
    if [ -n "${XDG_RUNTIME_DIR:-}" ] && [ -S "$XDG_RUNTIME_DIR/$wl_name" ]; then
        export WAYLAND_DISPLAY="$wl_name"
        return 0
    fi
    local dir sock
    for dir in "/run/user/$(id -u)" "/mnt/wslg/runtime-dir"; do
        if [ -S "$dir/$wl_name" ]; then
            export XDG_RUNTIME_DIR="$dir"
            export WAYLAND_DISPLAY="$wl_name"
            return 0
        fi
        if [ -z "${WAYLAND_DISPLAY:-}" ] && [ -d "$dir" ]; then
            for sock in "$dir"/wayland-*; do
                if [ -S "$sock" ]; then
                    export XDG_RUNTIME_DIR="$dir"
                    export WAYLAND_DISPLAY="$(basename "$sock")"
                    return 0
                fi
            done
        fi
    done

    echo "[ERR] No host Wayland compositor socket found (checked XDG_RUNTIME_DIR, /run/user/$(id -u), /mnt/wslg/runtime-dir)." >&2
    echo "      On Windows 11 make sure WSLg is enabled, or on Linux run inside a Wayland session." >&2
    exit 1
}

explorer_has_path_arg() {
    local skip_next=0 arg
    for arg in "$@"; do
        if [ "$skip_next" -eq 1 ]; then
            skip_next=0
            continue
        fi
        case "$arg" in
            --theme|--lang|--width|--height|--accent|--text-scale)
                skip_next=1
                ;;
            -*)
                ;;
            *)
                return 0
                ;;
        esac
    done
    return 1
}

ensure_explorer_sandbox() {
    local sandbox="$BUILD_DIR/app-sandbox"
    if [ ! -d "$sandbox" ]; then
        mkdir -p "$sandbox/Documents" "$sandbox/Notes" "$sandbox/Pictures"
        cat > "$sandbox/Documents/welcome.txt" <<'EOF'
Welcome to Brisa Files (host preview sandbox).
You can safely create, copy, move, rename, or delete files here.
Pass a custom directory via: make run-app APP=explorer ARGS="/path/to/dir"
EOF
        cat > "$sandbox/Notes/todo.txt" <<'EOF'
- Test dual-pane mode (F3)
- Test search (Ctrl+F)
- Test creating folders (Ctrl+Shift+N)
EOF
    fi
    echo "$sandbox"
}

settings_has_sandbox_flag() {
    local skip_next=0 arg
    for arg in "$@"; do
        if [ "$skip_next" -eq 1 ]; then
            skip_next=0
            continue
        fi
        case "$arg" in
            --sandbox|--no-sandbox)
                return 0
                ;;
            --theme|--accent|--lang|--page|--text-scale|--width|--height)
                skip_next=1
                ;;
        esac
    done
    return 1
}

ensure_settings_sandbox() {
    local sandbox="$BUILD_DIR/app-sandbox-settings"
    mkdir -p "$sandbox/etc" "$sandbox/home"
    echo "$sandbox"
}

editor_has_sandbox_flag() {
    local skip_next=0 arg
    for arg in "$@"; do
        if [ "$skip_next" -eq 1 ]; then
            skip_next=0
            continue
        fi
        case "$arg" in
            --sandbox|--no-sandbox)
                return 0
                ;;
            --theme|--accent|--lang|--line|--col|--text-scale|--width|--height)
                skip_next=1
                ;;
        esac
    done
    return 1
}

BUILD_ONLY=0
NO_BUILD=0

while [ $# -gt 0 ]; do
    case "$1" in
        --list)
            list_apps
            exit 0
            ;;
        --build-only)
            BUILD_ONLY=1
            shift
            ;;
        --no-build)
            NO_BUILD=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        --)
            shift
            break
            ;;
        -*)
            echo "[ERR] unknown option '$1'" >&2
            usage >&2
            exit 1
            ;;
        *)
            break
            ;;
    esac
done

if [ $# -lt 1 ] || [ -z "${1:-}" ]; then
    echo "[ERR] missing app name. Available apps:" >&2
    list_apps | sed 's/^/  - /' >&2
    echo "Example: make run-app APP=explorer" >&2
    exit 1
fi

APP="$1"
shift
APP_ARGS=("$@")

BIN=""
case "$APP" in
    ui-gallery)
        [ "$NO_BUILD" -eq 0 ] && build_ui_gallery
        BIN="$BUILD_DIR/ui-gallery"
        ;;
    desktop-shell)
        [ "$NO_BUILD" -eq 0 ] && build_desktop_shell
        BIN="$BUILD_DIR/desktop-shell"
        ;;
    havoc)
        if [ "$NO_BUILD" -eq 0 ]; then
            bash "$PROJECT_ROOT/scripts/build-wayland.sh"
            bash "$PROJECT_ROOT/scripts/gen-wayland-protocols.sh"
            bash "$PROJECT_ROOT/scripts/build-havoc.sh"
        fi
        BIN="$BUILD_DIR/havoc"
        ;;
    *)
        if [ "$NO_BUILD" -eq 0 ] && bash "$PROJECT_ROOT/scripts/build-apps.sh" has-source "$APP"; then
            build_libui
            bash "$PROJECT_ROOT/scripts/build-apps.sh" build "$APP"
        fi
        BIN="$(bash "$PROJECT_ROOT/scripts/build-apps.sh" bin "$APP" 2>/dev/null || true)"
        if [ -z "$BIN" ] || [ ! -x "$BIN" ]; then
            echo "[ERR] app '$APP' not found or not built. Available apps:" >&2
            list_apps | sed 's/^/  - /' >&2
            exit 1
        fi
        ;;
esac

if [ ! -x "$BIN" ]; then
    echo "[ERR] binary not found: $BIN" >&2
    exit 1
fi

if [ "$BUILD_ONLY" -eq 1 ]; then
    echo "[OK] built $APP: $BIN"
    exit 0
fi

setup_wayland_env

if [ "$(basename "$BIN")" = "explorer" ] && ! explorer_has_path_arg ${APP_ARGS[@]+"${APP_ARGS[@]}"}; then
    SANDBOX_DIR="$(ensure_explorer_sandbox)"
    APP_ARGS+=("$SANDBOX_DIR")
elif [ "$(basename "$BIN")" = "settings" ] && ! settings_has_sandbox_flag ${APP_ARGS[@]+"${APP_ARGS[@]}"}; then
    SANDBOX_DIR="$(ensure_settings_sandbox)"
    APP_ARGS+=("--sandbox" "$SANDBOX_DIR")
elif [ "$(basename "$BIN")" = "editor" ] && ! editor_has_sandbox_flag ${APP_ARGS[@]+"${APP_ARGS[@]}"}; then
    SANDBOX_DIR="$(ensure_explorer_sandbox)"
    APP_ARGS+=("--sandbox" "$SANDBOX_DIR")
fi

export BRISA_OS_DIR="$PROJECT_ROOT"
cd "$PROJECT_ROOT"
echo "[RUN] Wayland: ${XDG_RUNTIME_DIR:+$XDG_RUNTIME_DIR/}$WAYLAND_DISPLAY"
echo "[RUN] $BIN${APP_ARGS[*]:+ ${APP_ARGS[*]}}"
exec "$BIN" ${APP_ARGS[@]+"${APP_ARGS[@]}"}
