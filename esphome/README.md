# ESPHome status

`minimal-baseline.yaml` is the no-IP coexistence baseline. It deliberately omits
Wi-Fi association, API, MQTT, web server, captive portal, and OTA. Measure this
image before adding the Reticulum external component.

`esp-rns.yaml` adds the proof-of-feasibility `rns_leaf` external component at
160 MHz. It links microReticulum and ESP-NOW but still does not configure normal
Wi-Fi networking. The hard-coded identity and peer MAC are laboratory fixtures;
replace them with provisioned per-device storage/configuration before deployment.
