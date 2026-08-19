# ESP32 USB modem protocol, version 1

This normative protocol carries opaque complete Reticulum wire packets between
Linux and the ESP32 modem. It does not carry Reticulum identities privately,
nor does it add bytes to the ESP-NOW packet body.

## Framing

Each serial record is `COBS(decoded_frame) || 00`. COBS is the standard
Consistent Overhead Byte Stuffing encoding. A receiver discards a malformed
record and resumes at the next zero delimiter. The decoded frame is:

```text
u8 version (=1) | u8 type | u16-le payload length | u16-le sequence |
payload | u16-le CRC-16/X-25
```

CRC-16/X-25 has initial value `ffff`, reflected polynomial `8408`, final
ones-complement, and is computed over every preceding decoded byte. Payload is
at most 512 bytes so the metadata envelope can contain a 500-byte RNS packet;
`PACKET_TX` and raw `PACKET_RX` remain limited to 500. Malformed lengths, CRCs, versions, and unknown types are
rejected without allocating memory. Sequence wraps modulo 65536 and is only a
host/modem-local correlation key for `PACKET_TX`/`TX_RESULT`.

Types are `HELLO=1`, `PACKET_TX=2`, `PACKET_RX=3`, `TX_RESULT=4`, `STATUS=5`,
`ERROR=6`, `CONFIGURE=7`, and `PACKET_RX_META=10`. V1 broadcast modems reject the former
`PEER_ADD` and `PEER_REMOVE` controls; they are not part of the data plane.

`PACKET_TX` and `PACKET_RX` payloads are exactly one opaque RNS packet (1..500
bytes). `CONFIGURE` payload is one channel byte followed by the Linux
gateway's canonical 64-byte public identity. The modem derives its own
COMPLETE/START/CONT aliases from that public data using the V1 scheme in
`espnow-framing.md`; it never receives the private identity.

HELLO payload is `major, minor, u32-le capabilities, u16-le max_packet,
channel, complete_mac[6]`. It is emitted at boot and requested by sending an
empty HELLO. The current capability bits are bit 0 `MAC_ROLE` and bit 2
`BROADCAST_MEDIUM`. On reconnect the gateway must send CONFIGURE; it does not
replay a Reticulum peer table. The modem has bounded queues and reports BUSY
instead of silently accepting more work.

The tested Linux client retries only `QueueFull` for a bounded one-second
window, preserving the same opaque bytes. Other `ERROR` values are surfaced
immediately. This admission retry is local serial backpressure, not Reticulum
delivery retry and not a remote acknowledgement.

`STATUS` is an extensible little-endian `u32` counter array. V1 fields 0..11
are RX frames, RX packets, accepted RX fragments, RX queue drops, TX frames,
TX packets, TX callback failures, orphan continuations, reassembly timeouts,
aborted START state, oversized frames and RESERVED-role frames. Current modem
firmware appends fields 12..13 for current and minimum free heap. Hosts must
accept appended fields and must not require them from older V1 firmware.

The host treats an unsolicited sequence-zero `HELLO` as a modem reboot even
when the USB UART never disappeared. It clears readiness and reapplies
`CONFIGURE` from a separate worker so serial receive processing cannot deadlock.
The tested recovery path repeated this 20 times and restored the expected
`e6:84:23:d9:9d:10` COMPLETE MAC every time.

The modem serialises fragments for one local transmission. The qualified
physical profile emits two identical whole-packet broadcast copies separated
by 20 ms; each copy uses COMPLETE or a complete START/CONT pair. RNS duplicate
filtering/proof replay remains the correctness boundary. Every frame is emitted
to `ff:ff:ff:ff:ff:ff`; an ESP-NOW SDK broadcast peer registration,
where required, is strictly an SDK detail and does not represent a Reticulum
peer. `TX_RESULT` only means the serial request was accepted; ESP-NOW callback
status is diagnostic telemetry, never a Reticulum delivery proof.

Consequently the Linux Reticulum owner retains the packed packet until
its receipt is delivered or its bounded retry policy is exhausted. A retry is
another `PACKET_TX` carrying the same opaque packed bytes. The modem does not
parse proofs, mutate the packet, generate receiver acknowledgements, or decide
whether to retry. On the current embedded validation harness the same ownership
boundary exists above `EspNowInterface`, even though microReticulum and the
radio interface run on the same MCU.

The embedded three-node qualification validated that boundary with 20,000
logical DATA deliveries, 21,256 DATA attempts, zero final failures and zero
duplicate application dispatch. The tested owner policy permits seven total
attempts after three-second proof waits and bounded backoff. This measurement
does not make seven attempts part of the serial protocol: the Linux Reticulum
owner remains responsible for choosing and reporting its finite receipt policy.

`PACKET_RX_META` is the current receive record. Its payload is
`source_mac[6] | i8 RSSI | u16-le raw_length | u8 physical_frames | u8 flags |
raw_rns[raw_length]`. Flag bit 1 means the packet was reassembled; RSSI `-128`
means unavailable on the pinned Arduino-ESP32 2.0.17 callback API. The source
MAC is the canonical COMPLETE alias of the immediate physical transmitter.
The metadata is serial-envelope data: the gateway removes it before delivering
the exact `raw_rns` bytes to Reticulum. Legacy `PACKET_RX` remains accepted by
the host for older modem firmware.

The receive path queues only bounded radio frames in the callback. Loop context
keys START/CONT state by canonical source MAC, with four fixed slots. A
duplicate START replaces and counts the old state; orphan CONT, timeout,
oversize, RESERVED role and slot exhaustion are rejected and counted. Complete
packets forwarded through either receive record remain exact opaque RNS bytes;
physical metadata is never prepended to the bytes passed to RNS.

## Exact vectors

For type `PACKET_TX`, sequence `0x1234`, payload `01 00 02`, decoded bytes are
`01 02 03 00 34 12 01 00 02 c3 25`. COBS-delimited wire bytes are:

```text
04 01 02 03 04 34 12 01 04 02 c3 25 00
```

The empty-payload HELLO with sequence zero encodes and validates via the
independent Python implementation in `gateway/tests/test_protocol.py`. That
test also covers payload sizes 1, 250, 251, 499, and 500; invalid CRC; random
bytes before a delimiter; and sequence wrap.

Hardware injection additionally covered bad CRC, truncated COBS, declared
oversize, garbage before delimiter, unsupported version, unknown type and a
duplicate correlation sequence. Valid HELLO/STATUS resumed afterward without
reset, and the radio TX counter remained unchanged, proving malformed serial
input cannot become an ESP-NOW transmission.
