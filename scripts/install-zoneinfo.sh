#!/usr/bin/env bash
# Copies a curated set of time zones from the host's tzdata (/usr/share/zoneinfo) into
# DEST/usr/share/zoneinfo and points DEST/etc/localtime at the default zone (UTC).
# Usage: install-zoneinfo.sh DEST
set -e

DEST="$1"
SRC=/usr/share/zoneinfo
DEFAULT_ZONE="UTC"
ZONES=(
    UTC
    America/Argentina/Buenos_Aires America/Asuncion America/Bogota America/Caracas
    America/Chicago America/Denver America/Guayaquil America/La_Paz America/Lima
    America/Los_Angeles America/Mexico_City America/Montevideo America/New_York
    America/Santiago America/Sao_Paulo
    Atlantic/Canary Europe/Berlin Europe/London Europe/Madrid Europe/Paris
    Asia/Kolkata Asia/Shanghai Asia/Tokyo Australia/Sydney
)

if [ -z "$DEST" ] || [ ! -f "$SRC/$DEFAULT_ZONE" ]; then
    echo "[ERR] usage: $0 DEST (needs the host's tzdata in $SRC)" >&2
    exit 1
fi

for zone in "${ZONES[@]}"; do
    mkdir -p "$DEST/usr/share/zoneinfo/$(dirname "$zone")"
    cp -L "$SRC/$zone" "$DEST/usr/share/zoneinfo/$zone"
    chmod 0644 "$DEST/usr/share/zoneinfo/$zone"
done
ln -sfn "../usr/share/zoneinfo/$DEFAULT_ZONE" "$DEST/etc/localtime"
