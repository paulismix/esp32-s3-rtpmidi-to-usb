#!/usr/bin/env bash
# ============================================================
#  release.sh  —  builds the release firmware into release/vX.Y/
#
#  - takes the version from FW_VERSION in include/config.h
#  - builds WITHOUT credentials: all .env values are overridden with ""
#    (environment variables win over .env, see scripts/env_secrets.py)
#  - checks that no value from .env ended up in the binary
#  - writes:
#      esp32-s3-rtpmidi-to-usb-vX.Y.bin      merged image, flash at 0x0
#      esp32-s3-rtpmidi-to-usb-vX.Y-app.bin  application only, flash at 0x10000
#      SHA256SUMS.txt
#
#  Publishing on GitHub is a separate step (gh release create), done after approval.
#  Usage: scripts/release.sh
# ============================================================
set -euo pipefail
cd "$(dirname "$0")/.."

VERSION=$(sed -n 's/^#define FW_VERSION *"\(.*\)"/\1/p' include/config.h)
[ -n "$VERSION" ] || { echo "FW_VERSION not found in include/config.h" >&2; exit 1; }
NAME="esp32-s3-rtpmidi-to-usb-v$VERSION"
OUT="release/v$VERSION"
BUILD=".pio/build/waveshare154"
PIO_HOME="${PLATFORMIO_CORE_DIR:-$HOME/.platformio}"

echo "== Building $NAME without credentials"
export PLATFORMIO_SETTING_ENABLE_TELEMETRY=No
WIFI_SSID="" WIFI_PASSWORD="" WIFI_SSID2="" WIFI_PASSWORD2="" RTP_REMOTE_IP="" \
  pio run -e waveshare154 -t clean >/dev/null
WIFI_SSID="" WIFI_PASSWORD="" WIFI_SSID2="" WIFI_PASSWORD2="" RTP_REMOTE_IP="" \
  pio run -e waveshare154

# No value from .env may be inside the binary
if [ -f .env ]; then
  while IFS='=' read -r key val; do
    key=$(echo "$key" | tr -d ' ')
    case "$key" in ''|\#*) continue ;; esac
    val=$(echo "$val" | sed -e 's/^ *//' -e 's/ *$//' -e 's/^"\(.*\)"$/\1/' -e "s/^'\(.*\)'$/\1/")
    [ ${#val} -ge 4 ] || continue
    if grep -qF -- "$val" "$BUILD/firmware.bin"; then
      echo "ERROR: the value of $key from .env is inside firmware.bin - release aborted" >&2
      exit 1
    fi
  done < .env
  echo "== Secret check OK (no .env value in the binary)"
fi

mkdir -p "$OUT"
BOOT_APP0="$PIO_HOME/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin"
PY="$PIO_HOME/penv/bin/python"; [ -x "$PY" ] || PY=python3
"$PY" "$PIO_HOME/packages/tool-esptoolpy/esptool.py" --chip esp32s3 merge_bin \
  -o "$OUT/$NAME.bin" --flash_mode keep --flash_freq keep --flash_size keep \
  0x0     "$BUILD/bootloader.bin" \
  0x8000  "$BUILD/partitions.bin" \
  0xe000  "$BOOT_APP0" \
  0x10000 "$BUILD/firmware.bin"
cp "$BUILD/firmware.bin" "$OUT/$NAME-app.bin"
(cd "$OUT" && shasum -a 256 "$NAME.bin" "$NAME-app.bin" > SHA256SUMS.txt)

echo "== Done: $OUT"
ls -l "$OUT"
