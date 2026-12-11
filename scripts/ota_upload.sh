#!/usr/bin/env bash
# Upload display firmware to a GaggiMate over Wi-Fi (POST /api/firmware).
# Usage: GAGGIMATE_OTA_TOKEN=<token> scripts/ota_upload.sh <host> [firmware.bin]
# The token is the "Firmware Upload Token" from the web UI (Settings > General).
set -euo pipefail

HOST="${1:?Usage: GAGGIMATE_OTA_TOKEN=<token> $0 <host> [firmware.bin]}"
FIRMWARE="${2:-.pio/build/display/firmware.bin}"
TOKEN="${GAGGIMATE_OTA_TOKEN:?Set GAGGIMATE_OTA_TOKEN to the Firmware Upload Token configured on the machine}"

if [[ ! -f "$FIRMWARE" ]]; then
    echo "Firmware not found: $FIRMWARE (build it with: pio run -e display)" >&2
    exit 1
fi

echo "Uploading $FIRMWARE ($(wc -c <"$FIRMWARE" | tr -d ' ') bytes) to http://$HOST/api/firmware"
RESPONSE="$(mktemp)"
trap 'rm -f "$RESPONSE"' EXIT
STATUS=$(curl -sS --max-time 300 -o "$RESPONSE" -w "%{http_code}" -X POST \
    -H "X-OTA-Token: $TOKEN" -H "Content-Type: application/octet-stream" \
    --data-binary "@$FIRMWARE" "http://$HOST/api/firmware") || {
    echo "Could not reach $HOST" >&2
    exit 1
}

echo "HTTP $STATUS: $(cat "$RESPONSE")"
if [[ "$STATUS" != "200" ]]; then
    exit 1
fi
echo "The display restarts into the new firmware as soon as no brew, steam, water or flush is running."
