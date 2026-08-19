#!/usr/bin/env sh
set -eu
PIO="${PIO:-.venv/bin/pio}"
for env in esp01_1m_baseline nodemcuv2_baseline esp01_1m_linked nodemcuv2_linked esp01_1m_endpoint nodemcuv2_endpoint esp01_1m_espnow nodemcuv2_espnow; do
  "$PIO" run -e "$env"
done
