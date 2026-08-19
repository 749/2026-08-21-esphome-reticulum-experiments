#!/usr/bin/env sh
set -eu
TOOL="${SIZE_TOOL:-$HOME/.platformio/packages/toolchain-xtensa/bin/xtensa-lx106-elf-size}"
for elf in .pio/build/*/firmware.elf; do
  [ -f "$elf" ] || continue
  echo "$elf"
  "$TOOL" -A "$elf"
done
