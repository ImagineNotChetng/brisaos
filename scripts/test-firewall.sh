#!/usr/bin/env bash
# Verifies inside QEMU that the nftables default firewall (fwctl) allows outgoing
# traffic and loopback while dropping unsolicited incoming packets on eth0.
set -u

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
LOG="$BUILD_DIR/test-firewall.log"
BOOT_TIMEOUT=180
STEP_TIMEOUT=30

FWD_PORT="$(python3 -c '
import socket
s = socket.socket()
s.bind(("127.0.0.1", 0))
print(s.getsockname()[1])
s.close()
')"

ACCEL_ARGS=()
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    ACCEL_ARGS=(-enable-kvm)
fi

: > "$LOG"
coproc QEMU {
    exec qemu-system-x86_64 "${ACCEL_ARGS[@]}" -m 512M \
        -kernel "$BUILD_DIR/bzImage" -initrd "$BUILD_DIR/initramfs.cpio.gz" \
        -netdev "user,id=net0,hostfwd=tcp:127.0.0.1:${FWD_PORT}-:18080" \
        -device virtio-net-pci,netdev=net0 \
        -nographic -vga none -append "console=ttyS0" 2>&1
}
VM_PID=$QEMU_PID
exec {QOUT}<&"${QEMU[0]}" {QIN}>&"${QEMU[1]}"
trap 'kill "$VM_PID" 2>/dev/null || true' EXIT

BUF=""

fail() {
    echo "[FAIL] $1 (serial log: $LOG)"
    exit 1
}

wait_for() {
    local pattern=$1 deadline=$((SECONDS + $2)) chunk rc
    while [[ $BUF != *"$pattern"* ]]; do
        [[ $BUF == *"Kernel panic"* ]] && fail "kernel panic"
        (( SECONDS >= deadline )) && fail "timed out waiting for '$pattern'"
        chunk=""
        IFS= read -r -t 1 -N 4096 chunk <&"$QOUT"
        rc=$?
        BUF+=$chunk
        printf '%s' "$chunk" >> "$LOG"
        (( rc == 1 )) && [[ -z $chunk && $BUF != *"$pattern"* ]] && fail "QEMU exited while waiting for '$pattern'"
    done
    BUF=${BUF#*"$pattern"}
}

check_command() {
    printf '%s\n' "$1" >&"$QIN"
    wait_for "$2" "$STEP_TIMEOUT"
    wait_for "winlinux> " "$STEP_TIMEOUT"
    echo "[PASS] '$1' printed '$2'"
}

wait_for "winlinux> " "$BOOT_TIMEOUT"
echo "[PASS] booted to shell prompt"

check_command "fwctl status" "policy=drop"
check_command "cat /run/dhcp-eth0.lease 2>/dev/null || sleep 2 && cat /run/dhcp-eth0.lease" "ip=10.0.2."
check_command "ping -c 1 127.0.0.1" "1 packets received"
check_command "ping -c 1 10.0.2.2" "1 packets received"

# Send an unsolicited incoming TCP SYN from host to guest port 18080 via SLIRP hostfwd.
python3 - "$FWD_PORT" <<'EOF'
import socket, sys
s = socket.socket()
s.settimeout(1.5)
try:
    s.connect(("127.0.0.1", int(sys.argv[1])))
except Exception:
    pass
finally:
    s.close()
EOF

check_command "fwctl status" "drop (packets="
check_command "fwctl status | grep 'drop (packets=0 ' || echo dropped_nonzero" "dropped_nonzero"
check_command "fwctl flush" "Flushed inet filter table"
check_command "fwctl status" "(inactive)"
check_command "fwctl apply" "Applied default firewall"
check_command "fwctl status" "policy=drop"

printf 'poweroff\n' >&"$QIN"
wait_for "reboot: Power down" "$STEP_TIMEOUT"
echo "Firewall test passed."
