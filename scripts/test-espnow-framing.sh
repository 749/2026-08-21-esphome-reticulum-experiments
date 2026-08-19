#!/usr/bin/env bash
set -euo pipefail

repo_dir="$(cd "$(dirname "$0")/.." && pwd)"
output="${TMPDIR:-/tmp}/espnow-framing-test"
mac_output="${TMPDIR:-/tmp}/espnow-identity-mac-test"

g++ -std=c++17 -Wall -Wextra -Werror -pedantic \
  "$repo_dir/test/host/test_espnow_framing.cpp" -o "$output"
"$output"

g++ -std=c++17 -Wall -Wextra -Werror -pedantic \
  "$repo_dir/test/host/test_espnow_identity_mac.cpp" -lcrypto -o "$mac_output"
"$mac_output"
python3 "$repo_dir/test/host/test_espnow_identity_mac.py"
