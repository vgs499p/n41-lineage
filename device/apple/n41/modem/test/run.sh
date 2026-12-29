#!/usr/bin/env bash
# run.sh: the modem's loader against a made-up modem, on this computer
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); w=${WORK:-$(mktemp -d)}; mkdir -p "$w"
${CXX:-c++} -std=c++17 -O1 -g -fsanitize=address,undefined -Wall -Wextra "$here/test.cpp" "$here/../loader.cpp" -o "$w/modem-test" -pthread
"$w/modem-test" "$@"
