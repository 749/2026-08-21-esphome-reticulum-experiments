# Reticulum Link + Channel qualification

## Decision

**PASS on hardware (2026-08-15).** The ESPHome Native API carrier now uses:

`APIConnection -> byte-record adapter -> Buffer -> Channel -> Link -> Reticulum -> EspNowInterface`

The active microReticulum source is revision
`c6d2bbd485deb309f47f86dd70573663bc46f0f2` from the fork
`git@github.com:749/forks-microReticulum.git`, branch `feature/channel`.
This supersedes the earlier prerequisite failure at upstream revision
`40fa628809d57140180c1c833559ab96fec992c1`, whose Channel was only a shell.

## Wire contract

The embedded endpoint and reference RNS 1.4.2 use a SINGLE destination named
`esphome.api`, a Link Channel, and two Buffer streams: stream 7 from controller
to node and stream 11 from node to controller. Channel reports MDU 425 and
Buffer payload MDU 417 on this link.

Buffer is a byte stream, while ESPHome's pluggable API transport expects record
boundaries and message types. The carrier therefore places each protobuf body
in one small record:

```
u16 little-endian body length | u16 little-endian API message type | body
```

The maximum accepted logical body is 2,044 bytes. Both RX and TX rings are
bounded at 2,048 bytes. The ESP-NOW interface has a bounded eight-packet TX
admission queue because Channel can submit the next Link packet before the
physical callback for the previous packet. No carrier-level Packet receipt,
retry loop, or duplicate replay remains; Channel owns reliability, ordering,
windowing, and Link teardown.

The constrained ESP8266 build deliberately omits bzip2. Reference RNS Buffer
compression is opportunistic but is not negotiated, so Linux writers for this
profile must take RawChannelWriter's uncompressed path
(`RNS.RawChannelWriter.COMPRESSION_TRIES = 1`).

## Hardware evidence

The physical topology was Linux RNS 1.4.2 through the opaque ESP32 serial
modem on `/dev/ttyUSB0` to D1 minis on `/dev/ttyUSB2` (node A) and
`/dev/ttyUSB1` (node B), ESP-NOW channel 1. Node B uses qualification identity
variant 2 (`node_variant=2`); the identities produce distinct Reticulum
destinations and distinct hop-local ESP-NOW aliases.

| Gate                     | Result | Evidence                                                                                          |
| ------------------------ | -----: | ------------------------------------------------------------------------------------------------- |
| Raw bidirectional Buffer |   PASS | 20 + 1,024 + 4,096 bytes, byte exact; one Channel DATA loss injected and recovered                |
| Native API functional    |   PASS | Hello, entity list, subscribe, initial/sensor/binary states, dedup, ten ordered switch commands   |
| Large logical API body   |   PASS | 1,004-byte protobuf body over 417-byte Buffer MDU                                                 |
| 1,000 operations         |   PASS | 992 pings, 8 switches, 3 large bodies; zero loss, duplicate, ordering error, or disconnect        |
| 10,000 operations        |   PASS | 9,920 pings, 80 switches, 39 large bodies; zero loss, duplicate, ordering error, or disconnect    |
| 370-second idle          |   PASS | five server keepalives answered and post-idle client ping returned                                |
| ESP8266 restart          |   PASS | cached-identity/path Link replacement, then Hello and ping                                        |
| ESP32 modem restart      |   PASS | serial reconfiguration, replacement Link, then ping                                               |
| Two simultaneous nodes   |   PASS | two destinations and Links; 25 pings and 10 ordered switch commands per node; zero cross-dispatch |
| ESP8266 memory           |   PASS | static RAM 51,772 B; minimum heap 3,984 B during 10k; final sampled free heap 9,520 B             |
| Preserved roles          |   PASS | ESP8266 transport + leaf, ESP32 transport, and ESP32 modem all compile                            |

The final 10,000-operation run took 1,192.920 seconds. Its modem counters were
6,256 RX frames, 6,152 RX packets, 10,619 TX frames, 4,742 TX packets, 96 RX
fragments, zero RX queue drops, and zero TX callback failures. Free heap
rebounded above 11 KiB between bursts and did not decline progressively.

The successful sender uses batches of 17 ordinary ping records. Exploratory
64-record bursts were intentionally retained as negative envelope evidence:
they exhausted the constrained heap/admission path. Repetitive reference
Buffer payloads also exposed the unnegotiated bzip2 incompatibility. These are
capacity constraints, not hidden successful endurance results.

Primary logs are:

- `results/logs/buffer-hardware-20260815-v6.jsonl`
- `results/logs/esphome-buffer-functional-20260815-v2.jsonl`
- `results/logs/esphome-buffer-endurance-1000-20260815-v3.jsonl`
- `results/logs/esphome-buffer-endurance-10000-20260815-v5.jsonl`
- `results/logs/esphome-buffer-idle-20260815-v2.jsonl`
- `results/logs/esphome-buffer-node-restart-20260815-v2.jsonl`
- `results/logs/esphome-buffer-modem-restart-20260815.jsonl`
- `results/logs/esphome-buffer-two-node-20260815-v5.jsonl`
- matching `esphome-buffer-node-*.log` serial captures

Restart and idle results are recorded separately because stacking node reset,
modem reset, and idle in one Link session deliberately triggers multiple Link
replacements. Every accepted gate includes a successful post-event API ping.
