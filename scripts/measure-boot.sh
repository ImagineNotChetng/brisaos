#!/usr/bin/env bash
# Measures build/bzImage size and boot time over N headless initramfs boots (default 5).
# Reports, averaged over the runs:
#   kernel: kernel timestamp of "Run /init as init process" (time spent in the kernel)
#   prompt: wall-clock seconds from QEMU start until the first "winlinux> " prompt
# Usage: scripts/measure-boot.sh [runs]
set -u

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
RUNS="${1:-5}"
TIMEOUT=120

ACCEL_ARGS=()
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    ACCEL_ARGS=(-enable-kvm)
fi

echo "bzImage: $(stat -c %s "$BUILD_DIR/bzImage") bytes"
echo "initramfs: $(stat -c %s "$BUILD_DIR/initramfs.cpio.gz") bytes"
[ -d "$BUILD_DIR/modules" ] && echo "modules: $(du -sb "$BUILD_DIR/modules" | cut -f1) bytes"

total_kernel=0
total_prompt=0
for run in $(seq "$RUNS"); do
    log="$BUILD_DIR/measure-boot.log"
    : > "$log"
    start=$(date +%s.%N)
    coproc QEMU {
        exec qemu-system-x86_64 "${ACCEL_ARGS[@]}" -m 512M \
            -kernel "$BUILD_DIR/bzImage" -initrd "$BUILD_DIR/initramfs.cpio.gz" \
            -nographic -vga none -append "console=ttyS0" 2>&1
    }
    pid=$QEMU_PID
    exec {qout}<&"${QEMU[0]}"
    buf=""
    deadline=$((SECONDS + TIMEOUT))
    while [[ $buf != *"winlinux> "* ]] && (( SECONDS < deadline )); do
        chunk=""
        IFS= read -r -t 1 -N 4096 chunk <&"$qout"
        buf+=$chunk
    done
    end=$(date +%s.%N)
    printf '%s' "$buf" > "$log"
    kill "$pid" 2>/dev/null
    wait "$pid" 2>/dev/null
    exec {qout}<&-
    if [[ $buf != *"winlinux> "* ]]; then
        echo "[ERR] run $run: no prompt within ${TIMEOUT}s (see $log)" >&2
        exit 1
    fi
    kernel=$(grep -a "Run /init as init process" "$log" | sed -n 's/^\[ *\([0-9.]*\)\].*/\1/p' | head -n 1)
    prompt=$(echo "$end - $start" | bc)
    echo "run $run: kernel ${kernel}s, prompt ${prompt}s"
    total_kernel=$(echo "$total_kernel + $kernel" | bc)
    total_prompt=$(echo "$total_prompt + $prompt" | bc)
done
echo "average: kernel $(echo "scale=3; $total_kernel / $RUNS" | bc)s, prompt $(echo "scale=3; $total_prompt / $RUNS" | bc)s"
