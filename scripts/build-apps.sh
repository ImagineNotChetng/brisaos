#!/usr/bin/env bash
# Discovers and builds BrisaOS application repositories located in BRISA_APPS_DIR
# (defaults to ../brisa-apps if present, or ./apps) and installs binaries and .app
# descriptors into a target rootfs/initramfs staging directory when DESTDIR is set.
#
# Usage:
#   build-apps.sh build               # compiles all discovered apps into build/apps/<name>/
#   build-apps.sh install <DESTDIR>   # installs built binaries, .app files, icons, locales
#   build-apps.sh test                # runs `make check` and `make unit-test` in each app
set -euo pipefail

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"

if [ -n "${BRISA_APPS_DIR:-}" ]; then
    APPS_DIR="$BRISA_APPS_DIR"
elif [ -d "$PROJECT_ROOT/apps" ]; then
    APPS_DIR="$PROJECT_ROOT/apps"
elif [ -d "$PROJECT_ROOT/../brisa-apps" ]; then
    APPS_DIR="$(cd "$PROJECT_ROOT/../brisa-apps" && pwd)"
else
    exit 0
fi

if [ ! -d "$APPS_DIR" ]; then
    exit 0
fi

discover_apps() {
    local d
    for d in "$APPS_DIR"/*; do
        if [ -d "$d" ] && [ -f "$d/Makefile" ]; then
            echo "$d"
        fi
    done
}

CMD="${1:-build}"
DESTDIR="${2:-}"

case "$CMD" in
    build)
        while IFS= read -r app_dir; do
            app_name="$(basename "$app_dir")"
            app_build="$BUILD_DIR/apps/$app_name"
            echo "[APP] Building $app_name..."
            make -C "$app_dir" BRISA_OS_DIR="$PROJECT_ROOT" BUILD_DIR="$app_build"
            cp "$app_build/$app_name" "$BUILD_DIR/$app_name"
        done < <(discover_apps)
        ;;
    install)
        if [ -z "$DESTDIR" ]; then
            echo "[ERR] usage: $0 install DESTDIR" >&2
            exit 1
        fi
        while IFS= read -r app_dir; do
            app_name="$(basename "$app_dir")"
            if [ -x "$BUILD_DIR/$app_name" ]; then
                mkdir -p "$DESTDIR/bin"
                cp "$BUILD_DIR/$app_name" "$DESTDIR/bin/$app_name"
                chmod 0755 "$DESTDIR/bin/$app_name"
            fi
            if [ -d "$app_dir/share/apps" ]; then
                mkdir -p "$DESTDIR/usr/share/apps"
                cp "$app_dir/share/apps/"*.app "$DESTDIR/usr/share/apps/" 2>/dev/null || true
                chmod 0644 "$DESTDIR/usr/share/apps/"*.app 2>/dev/null || true
            fi
            if [ -d "$app_dir/share/icons" ]; then
                mkdir -p "$DESTDIR/usr/share/icons"
                cp "$app_dir/share/icons/"*.svg "$DESTDIR/usr/share/icons/" 2>/dev/null || true
                chmod 0644 "$DESTDIR/usr/share/icons/"*.svg 2>/dev/null || true
            fi
        done < <(discover_apps)
        ;;
    test)
        while IFS= read -r app_dir; do
            app_name="$(basename "$app_dir")"
            app_build="$BUILD_DIR/apps/$app_name"
            echo "[APP] Checking and unit-testing $app_name..."
            make -C "$app_dir" BRISA_OS_DIR="$PROJECT_ROOT" BUILD_DIR="$app_build" check
            make -C "$app_dir" BRISA_OS_DIR="$PROJECT_ROOT" BUILD_DIR="$app_build" unit-test
        done < <(discover_apps)
        ;;
    *)
        echo "[ERR] unknown command '$CMD' (expected build|install|test)" >&2
        exit 1
        ;;
esac
