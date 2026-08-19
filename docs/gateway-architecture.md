# Optional Reticulum ownership and Linux gateway

Linux ownership is the preferred gateway architecture, not a requirement for
all ESP32 devices. Three deployment profiles are deliberately supported:

1. `esp32_modem`: Linux owns reference Reticulum and the ESP32 is an opaque
   serial/ESP-NOW packet radio. No microReticulum library is linked.
2. Existing embedded endpoint/controller profiles: the MCU owns
   microReticulum directly.
3. `esp32_transport`: an independent ESP32 owns microReticulum, enables
   Transport, and can be deployed without USB or a Linux process.

Linux owns Reticulum identity, crypto, packet parsing, proofs, and routing.
The ESP32 modem owns only USB framing. Its reusable `EspNowInterface` owns
channel setup, broadcast TX, MAC-role selection, bounded radio queues, and
per-source exact packet fragmentation/reassembly.

```text
Reticulum (Linux) -> EspNowSerialInterface -> COBS USB -> ESP32 modem
                                                     -> ESP-NOW MAC_ROLE -> node
```

The gateway's `EspNowInterface` is a Reticulum 1.4.2 external interface. It
calls `send_packet()` for packed RNS data and feeds inbound packets to the one
reference `RNS.Transport` instance. Its serial client detects a boot `HELLO`,
reconnects, and reapplies the channel and canonical public identity. Persistent
gateway identity belongs in the mounted
`/var/lib/esphome-reticulum` directory, never in the image or modem.

The private identity file is opened only by Linux RNS. The modem receives the
64-byte public half in `CONFIGURE`, derives the normative V1 COMPLETE/START/CONT
aliases, and never receives private key bytes.

The firmware `EspNowInterface` is not inherently a serial layer. The current
modem consumer maps complete opaque packets to COBS/CRC. The
`firmware/esp32-transport` microReticulum adapter includes the exact same
implementation directly, with
its own persistent identity, no USB, and no ESP-NOW next-hop table. If it
forwards a packet, Reticulum makes that semantic decision and the interface
re-emits exact RNS bytes using the relay's own hop-local MAC aliases.

Historical standalone-Packet qualification tools retain `retry_exact()` and
`ProvenDuplicateReplay` so old measurements remain reproducible. They are not
installed by the production gateway and are not part of the Buffer carrier.
Channel owns retransmission and duplicate/order handling end to end. Neither
policy exists in the opaque modem.

Queues are bounded: 32 host inbound packets, two responses per pending serial
sequence, eight ESP32 radio callback slots (seven usable ring entries), four
source-keyed reassembly slots, and one active modem TX packet. Overflow is
counted; it is never converted into malformed radio traffic.

The modem reports `QueueFull` while that one TX packet is active. The Linux
client retries only this error for a bounded one-second window and counts the
retries; malformed and all other modem errors fail immediately. This physical
backpressure is distinct from Channel reliability.

Run natively with `PYTHONPATH=gateway gateway/.venv/bin/python -m
esphome_reticulum_gateway.main gateway/config/gateway.example.yaml`. Build with
`docker compose -f gateway/docker-compose.yml up --build`, setting
`MODEM_DEVICE` to a stable `/dev/serial/by-id/...` path. The process uses host
networking for later ESPHome/mDNS work, but no Wi-Fi/IP association exists on
the modem radio path.

The service generates an ordinary RNS configuration containing exactly one
external interface:

```ini
[[ESP-NOW Shared Medium]]
  type = EspNowInterface
  enabled = Yes
  mode = full
  port = /dev/serial/by-id/...
  speed = 921600
  channel = 1
  identity_file = /var/lib/esphome-reticulum/identity
```

Current evidence is hardware-functional with attached ESP8266 A and B and
endurance-proven for 10,000 mixed requests / 20,000 logical DATA deliveries.
The standalone relay is compile- and boot-proven; multi-hop forwarding remains
explicitly unproven and belongs to the next milestone.

## Channel qualification status

The active connected-carrier layering is `APIConnection -> bounded API record
adapter -> Buffer -> Channel -> Link -> Reticulum -> EspNowInterface`. Link and
Channel remain end to end through transparent Transport relays; the modem and
shared broadcast physical interface remain opaque. The forked microReticulum
`feature/channel` revision `c6d2bbd485deb309f47f86dd70573663bc46f0f2`
interoperated with reference RNS 1.4.2 on hardware through the 10,000-operation
gate. See [`channel-qualification.md`](channel-qualification.md).
