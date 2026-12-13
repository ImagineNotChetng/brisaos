#!/usr/bin/env bash
# Discovers and builds BrisaOS application repositories located in BRISA_APPS_DIR
# (defaults to ../brisa-apps if present, or ./apps) and installs binaries and .app
# descriptors into a target rootfs/initramfs staging directory when DESTDIR is set.
#
# Usage:
#   build-apps.sh build [app]         # compiles all discovered apps (or one app) into build/apps/<name>/
#   build-apps.sh install <DESTDIR>   # installs built binaries, .app files, icons, locales
#   build-apps.sh test                # runs `make check` and `make unit-test` in each app
#   build-apps.sh list                # prints discovered app names (one per line)
#   build-apps.sh bin <app>           # prints the built binary path for <app>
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
    APPS_DIR=""
fi

discover_apps() {
    local d
    if [ -z "$APPS_DIR" ] || [ ! -d "$APPS_DIR" ]; then
        return 0
    fi
    for d in "$APPS_DIR"/*; do
        if [ -d "$d" ] && [ -f "$d/Makefile" ]; then
            echo "$d"
        fi
    done
}

app_exec_name() {
    local app_dir="$1"
    local desc exec_line bin
    for desc in "$app_dir"/share/apps/*.app; do
        if [ -f "$desc" ]; then
            exec_line="$(sed -n 's/^[[:space:]]*exec[[:space:]]*=[[:space:]]*//p' "$desc" | head -n 1 | tr -d '\r')"
            bin="${exec_line%% *}"
            bin="${bin##*/}"
            if [ -n "$bin" ]; then
                echo "$bin"
                return 0
            fi
        fi
    done
    basename "$app_dir"
}

find_app_dir() {
    local target="$1"
    local app_dir app_name exec_bin desc id_val
    while IFS= read -r app_dir; do
        [ -n "$app_dir" ] || continue
        app_name="$(basename "$app_dir")"
        if [ "$app_name" = "$target" ]; then
            echo "$app_dir"
            return 0
        fi
        exec_bin="$(app_exec_name "$app_dir")"
        if [ "$exec_bin" = "$target" ]; then
            echo "$app_dir"
            return 0
        fi
        for desc in "$app_dir"/share/apps/*.app; do
            if [ -f "$desc" ]; then
                id_val="$(sed -n 's/^[[:space:]]*id[[:space:]]*=[[:space:]]*//p' "$desc" | head -n 1 | tr -d '\r' | xargs)"
                if [ "$id_val" = "$target" ]; then
                    echo "$app_dir"
                    return 0
                fi
            fi
        done
    done < <(discover_apps)
    return 1
}

find_app_bin() {
    local app_name="$1"
    local app_dir="${2:-}"
    local app_build="$BUILD_DIR/apps/$app_name"
    local cand

    if [ -n "$app_dir" ]; then
        cand="$app_build/$(app_exec_name "$app_dir")"
        if [ -x "$cand" ] && [ -f "$cand" ]; then
            echo "$cand"
            return 0
        fi
    fi
    if [ -x "$app_build/$app_name" ] && [ -f "$app_build/$app_name" ]; then
        echo "$app_build/$app_name"
        return 0
    fi
    if [ -d "$app_build" ]; then
        for cand in "$app_build"/*; do
            case "$(basename "$cand")" in
                test_*|*.o|*.a) continue ;;
            esac
            if [ -x "$cand" ] && [ -f "$cand" ]; then
                echo "$cand"
                return 0
            fi
        done
    fi
    return 1
}

# Removes cached app object files older than BrisaOS UI/GFX headers to prevent ABI drift.
invalidate_stale_app_objs() {
    local app_build="$1"
    [ -d "$app_build" ] || return 0
    local obj hdr
    while IFS= read -r obj; do
        [ -f "$obj" ] || continue
        for hdr in "$PROJECT_ROOT"/src/ui/*.hpp "$PROJECT_ROOT"/src/gfx/*.hpp "$PROJECT_ROOT"/src/gfx/*.h; do
            if [ -f "$hdr" ] && [ "$hdr" -nt "$obj" ]; then
                rm -f "$obj"
                break
            fi
        done
    done < <(find "$app_build" -type f -name '*.o')
}

CMD="${1:-build}"
ARG2="${2:-}"

case "$CMD" in
    build)
        if [ -n "$ARG2" ]; then
            app_dir="$(find_app_dir "$ARG2" || true)"
            if [ -z "$app_dir" ]; then
                echo "[ERR] app '$ARG2' not found in ${APPS_DIR:-apps or ../brisa-apps}" >&2
                exit 1
            fi
            app_name="$(basename "$app_dir")"
            app_build="$BUILD_DIR/apps/$app_name"
            invalidate_stale_app_objs "$app_build"
            echo "[APP] Building $app_name..."
            make -C "$app_dir" BRISA_OS_DIR="$PROJECT_ROOT" BUILD_DIR="$app_build"
        else
            while IFS= read -r app_dir; do
                [ -n "$app_dir" ] || continue
                app_name="$(basename "$app_dir")"
                app_build="$BUILD_DIR/apps/$app_name"
                invalidate_stale_app_objs "$app_build"
                echo "[APP] Building $app_name..."
                make -C "$app_dir" BRISA_OS_DIR="$PROJECT_ROOT" BUILD_DIR="$app_build"
            done < <(discover_apps)
        fi
        ;;
    install)
        if [ -z "$ARG2" ]; then
            echo "[ERR] usage: $0 install DESTDIR" >&2
            exit 1
        fi
        while IFS= read -r app_dir; do
            [ -n "$app_dir" ] || continue
            app_name="$(basename "$app_dir")"
            app_build="$BUILD_DIR/apps/$app_name"
            make -C "$app_dir" BRISA_OS_DIR="$PROJECT_ROOT" BUILD_DIR="$app_build" install DESTDIR="$ARG2"
        done < <(discover_apps)
        ;;
    test)
        while IFS= read -r app_dir; do
            [ -n "$app_dir" ] || continue
            app_name="$(basename "$app_dir")"
            app_build="$BUILD_DIR/apps/$app_name"
            echo "[APP] Checking and unit-testing $app_name..."
            make -C "$app_dir" BRISA_OS_DIR="$PROJECT_ROOT" BUILD_DIR="$app_build" check
            make -C "$app_dir" BRISA_OS_DIR="$PROJECT_ROOT" BUILD_DIR="$app_build" unit-test
        done < <(discover_apps)
        ;;
    list)
        while IFS= read -r app_dir; do
            [ -n "$app_dir" ] || continue
            basename "$app_dir"
        done < <(discover_apps)
        ;;
    has-source)
        [ -n "$ARG2" ] && find_app_dir "$ARG2" >/dev/null
        ;;
    bin)
        if [ -z "$ARG2" ]; then
            echo "[ERR] usage: $0 bin <app>" >&2
            exit 1
        fi
        app_dir="$(find_app_dir "$ARG2" || true)"
        if [ -n "$app_dir" ]; then
            find_app_bin "$(basename "$app_dir")" "$app_dir"
        elif [ -d "$BUILD_DIR/apps/$ARG2" ]; then
            find_app_bin "$ARG2"
        else
            # Also match prebuilt binary by name under build/apps/*/<ARG2> (e.g. bterm).
            for d in "$BUILD_DIR/apps"/*; do
                if [ -x "$d/$ARG2" ] && [ -f "$d/$ARG2" ]; then
                    echo "$d/$ARG2"
                    exit 0
                fi
            done
            exit 1
        fi
        ;;
    *)
        echo "[ERR] unknown command '$CMD' (expected build|install|test|list|bin)" >&2
        exit 1
        ;;
esac
