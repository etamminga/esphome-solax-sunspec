#!/bin/sh
# Build sunspec_server.cpp for this computer and run the host tests against it.
set -e
cd "$(dirname "$0")"
OUT="${TMPDIR:-/tmp}/sunspec_harness"
${CXX:-c++} -std=c++17 -Wall -Wextra -I stubs -I ../../components/sunspec_server \
  harness.cpp ../../components/sunspec_server/sunspec_server.cpp -o "$OUT"
python3 test_sunspec.py "$OUT"

${CXX:-c++} -std=c++17 -Wall -Wextra -I stubs -I ../../components/rs485_resync \
  test_rs485_resync.cpp ../../components/rs485_resync/rs485_resync.cpp -o "${OUT}_resync"
"${OUT}_resync"
