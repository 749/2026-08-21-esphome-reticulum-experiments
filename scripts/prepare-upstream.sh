#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$repo_root"

git submodule update --init --recursive

apply_patch_once() {
  local module="$1"
  local patch_file="$2"

  if git -C "$module" apply --unidiff-zero --reverse --check "$repo_root/$patch_file" >/dev/null 2>&1; then
    printf 'already applied: %s\n' "$patch_file"
    return
  fi

  git -C "$module" apply --unidiff-zero --check "$repo_root/$patch_file"
  git -C "$module" apply --unidiff-zero "$repo_root/$patch_file"
  printf 'applied: %s\n' "$patch_file"
}

apply_patch_once upstream/microStore patches/microStore-esp8266.patch
apply_patch_once upstream/microReticulum patches/microReticulum-esp8266.patch
apply_patch_once upstream/microReticulum patches/microReticulum-public-key-cache.patch
apply_patch_once upstream/microReticulum patches/microReticulum-inbound-diagnostics.patch
if [[ "${ENABLE_LEGACY_PACKET_RETRY:-0}" == "1" ]]; then
  apply_patch_once upstream/microReticulum patches/microReticulum-proof-retry.patch
fi
apply_patch_once upstream/esphome patches/esphome-2026.7.4-api-message-transport.patch
