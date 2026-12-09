#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
if ! command -v idf.py >/dev/null; then
  echo '先执行 source <ESP-IDF v5.5.3>/export.sh' >&2
  exit 1
fi
if [[ "$(idf.py --version)" != 'ESP-IDF v5.5.3' ]]; then
  echo '此基线要求 ESP-IDF v5.5.3' >&2
  exit 1
fi
auth=OFF
board=sila
while [[ $# -gt 0 ]]; do
  case "$1" in
    --software-auth) auth=ON; shift ;;
    --board)
      [[ $# -ge 2 ]] || { echo '--board requires sila or corep4x' >&2; exit 2; }
      board="$2"; shift 2 ;;
    *) echo 'Usage: scripts/build.sh [--board sila|corep4x] [--software-auth]' >&2; exit 2 ;;
  esac
done
case "$board" in
  sila) idf.py -DCARPLAY_C6_ADDON=OFF -B build -DSDKCONFIG="$PWD/sdkconfig" -DSDKCONFIG_DEFAULTS=sdkconfig.defaults -DIDF_TARGET=esp32p4 -DTAB5_SOFTWARE_AUTH="$auth" build ;;
  corep4x)
    # Only solve the locked graph. The informational upgrade check can add
    # Kconfig requirements from a newer, unselected esp_hosted version.
    # https://github.com/espressif/idf-component-manager/issues/119
    IDF_COMPONENT_CHECK_NEW_VERSION=0 idf.py -DCARPLAY_C6_ADDON=ON -B build-corep4x -DSDKCONFIG="$PWD/build-corep4x/sdkconfig" \
      '-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;config/corep4x.defaults' \
      -DIDF_TARGET=esp32p4 -DTAB5_SOFTWARE_AUTH="$auth" build ;;
  *) echo "Unknown board: $board (expected sila or corep4x)" >&2; exit 2 ;;
esac
