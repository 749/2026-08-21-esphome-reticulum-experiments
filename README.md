# ESP8266 microReticulum feasibility study

This workspace pins and empirically tests upstream microReticulum on 1 MB and
4 MB ESP8266 board classes. See `REPORT.md` for conclusions and evidence.

Clone and prepare the pinned upstream dependencies with:

```sh
git clone --recurse-submodules <repository-url>
./scripts/prepare-upstream.sh
```

The preparation script is idempotent. It initializes the `microReticulum`,
`microStore`, and `Crypto` submodules and applies the separately reviewable
ESP8266, cached-identity, and diagnostic patches under `patches/`.

Build with `PIO=.venv/bin/pio scripts/build-all.sh`. Runtime serial output uses
`METRIC,name,value` records at 115200 baud.

ESPHome 2026.7.4 experiments are in `esphome/`: `minimal-baseline.yaml` is the
no-IP baseline and `esp-rns.yaml` adds the measured Reticulum/ESP-NOW external
component. Hardware logs are append-only files under `results/logs/`.

The full-packet ESP-NOW v1 framing experiment is documented in
`docs/espnow-framing.md`. Run its portable boundary and error-injection tests
with `scripts/test-espnow-framing.sh`.

The next Linux-owned Reticulum architecture starts in `firmware/esp32-modem/`
and `gateway/`. Its serial protocol is specified in `docs/modem-protocol.md`;
the ESP32 modem contains no microReticulum dependency. Its packet-oriented
`EspNowInterface` remains reusable by a future ESP32 microReticulum Transport
node, which is not yet implemented or proven.
