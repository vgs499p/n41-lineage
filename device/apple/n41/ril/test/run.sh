#!/usr/bin/env bash
# run.sh [INCLUDE]: the radio library against a made-up modem, on this computer. INCLUDE holds
# telephony/ril.h (from android_hardware_ril); without it, that header is downloaded.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); w=$(mktemp -d); inc=${1:-$w/include}
[[ -s $inc/telephony/ril.h ]] || { mkdir -p "$inc/telephony"; for h in ril ril_cdma_sms ril_nv_items ril_msim; do
  curl -fsSL --retry 4 --max-time 60 "https://raw.githubusercontent.com/LineageOS/android_hardware_ril/lineage-19.1/include/telephony/$h.h" -o "$inc/telephony/$h.h"; done; }
${CXX:-c++} -std=c++17 -O1 -g -fsanitize=address,undefined -I"$inc" "$here/test.cpp" "$here/../qmi.cpp" -o "$w/ril-test" -pthread
"$w/ril-test"
