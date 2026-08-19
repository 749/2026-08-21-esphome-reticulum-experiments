# microReticulum on ESP8266: empirical feasibility report

Study date: 2026-08-13. Compile/link results and initial runtime measurements
were obtained on a 4 MB Wemos D1 mini (ESP8266EX, MAC `8c:aa:b5:7b:db:35`).

## Answers

1. **Can microReticulum compile for ESP8266? YES WITH PATCHES.**
2. **Can a genuine Reticulum leaf endpoint run reliably? YES for the tested
   always-on lifecycle.** Genuine receive, authentication/decryption,
   application dispatch, standalone proofs and 1,000 repeated transactions work
   between two D1 minis. Automated deep-sleep endurance remains separate work.
3. **Is it practical with ESPHome? YES.** ESPHome 2026.7.4 plus the measured
   endpoint retains 35,840 bytes heap after an encrypted send.
4. **Is it practical with custom firmware? YES for continued engineering.** A
   genuine encrypted/proven exchange and both 1,000-operation endurance runs
   completed with more than 31 KB minimum free heap.
5. **Is ESP-NOW transport practical? YES.** Two D1 minis exchange raw Reticulum
   packets and proofs on a fixed channel without AP association or IP networking.

**Primary recommendation: B — ESPHome + Reticulum with a small generic API
message-transport seam.** The no-IP ESPHome endpoint compiles, boots, restores
its cached identity, encrypts and sends over ESP-NOW with excellent heap margin.
The 2026.7.4 source investigation found that discovery, initial-state handling,
subscriptions, commands, entity keys, service dispatch and batching should be
retained in `APIConnection`; implementing separate entity adapters around
`api_pb2` would duplicate too much Native API behavior. A small upstreamable
ESPHome core refactor should inject a message transport and separate the
semantic client hub from the TCP listener.

### Home Assistant-facing Native API gateway (2026-08-15)

**Decision: PASS for the transport gateway milestone.** The Linux service now
publishes one ordinary plaintext ESPHome Native API TCP listener per configured
node and translates only framing and connection lifetime. It maps
`00 | varint length | varint type | protobuf body` to Buffer's
`u16-le length | u16-le type | protobuf body`; it never decodes entity
semantics. Each TCP client owns one Link/Channel/Buffer session, failed Links
close that client, queues and write stalls are bounded, and a second concurrent
client for the same node is rejected.

The official `aioesphomeapi` 42.8.0 client discovered two independently named
physical ESP8266 nodes through ports 6053 and 6054, received binary sensor,
sensor, and switch entities plus initial states, and observed 10/10 ordered
switch transitions per node with zero cross-dispatch. A mixed 1,000-operation
run completed in 537.555 seconds: 980 ordinary pings, ten 1,004-byte protobuf
bodies, and ten switch commands, with zero loss, duplicates, ordering errors,
or cross-dispatch.

A stricter follow-up cleared all initial-state callbacks and then required a
new sensor callback and a new binary-sensor callback from each node's two-second
publisher. Both nodes passed, proving live state delivery separately from
`InitialStateIterator`; node A connected on its first attempt and node B on its
second.

Lifecycle qualification passed without reflashing: a gateway restart restored
both nodes on the first client attempt; an in-process ESP32 modem reset restored
both endpoints without restarting the gateway; and holding node A in reset for
32.776 seconds caused its client to disconnect while node B remained
controllable, followed by first-attempt node A recovery. Cold simultaneous Link
establishment is not perfectly prompt: some runs required up to four bounded
client attempts because Hello or initial-state delivery timed out. This is
compatible with stock ESPHome reconnect behavior but remains the main measured
reliability limitation.

The gateway used 48,496 KiB RSS, nine threads, and ten file descriptors after a
fresh restart, and 50,632 KiB RSS with the same thread/descriptor counts after
lifecycle testing. Unit tests cover framing fragmentation/batching, invalid and
oversize input, bounded queues, lifecycle reset handling, and existing modem
protocol behavior (21/21 PASS). The Python wheel and the ESP32 modem,
ESP32 Transport, ESP8266 Transport, and ESP8266 leaf profiles all build.

The LAN-facing socket is deliberately plaintext; Reticulum Link encryption
protects the radio side, but deployments must place the TCP listeners on a
trusted LAN or private boundary. Native API Noise and mDNS advertisement are
deferred. No Home Assistant instance was available, so actual HA integration is
not claimed; the official integration client library is the completed minimum
proof. A 10,000-operation gateway rerun was not practical at the measured rate
(about 90 minutes projected) and is explicitly deferred; the carrier's earlier
10,000-operation qualification remains separate evidence.

Machine-readable gateway evidence is in `results/logs/native-gateway-*-20260815.json`.

### Cold simultaneous-Link diagnosis (2026-08-15)

The remaining cold-start reconnect behavior has been isolated. Across 191
primary diagnostic trials, fresh zero-separation Hello completed for both nodes
in 48/50 trials (A 48/50, B 50/50), while A alone passed 8/10 and B alone
passed 10/10. The two fresh failures stopped before Linux Link ACTIVE; no
failure occurred after a successful Hello. Bare Link/Buffer opens passed 10/10,
and a separate two-node Link+Channel+Buffer firmware echoed an exact application
payload in both directions in 10/10 cold trials without ESPHome.

The root is one-shot Link-establishment loss on the broadcast medium, amplified
by microReticulum Link lifecycle defects on the constrained responder. Its Link
watchdog remains an unported commented block, so an incoming Link that misses
LRRTT can remain in HANDSHAKE indefinitely, and closed Link/Channel objects also
form a shared-pointer ownership cycle. Repeated gateway-cold/node-warm trials
therefore consume roughly 2.6–3.4 KiB per retained generation until Link setup
fails or the ESP8266 reboots. Modem queues, Linux scheduling, Buffer, Channel,
ESPHome discovery and initial-state traffic were rejected by correlated evidence.

No workaround was installed. The recommended next task is a microReticulum Link
lifecycle patch plus dropped-LRRTT regression, followed by separate review of a
protocol-compatible bounded establishment recovery. Full timing, reset matrices,
taxonomy, timeout audit and fix-layer ranking are in
[`docs/cold-start-investigation.md`](docs/cold-start-investigation.md).

### Link + Channel replacement qualification (2026-08-15)

**Decision: PASS; activate the Buffer/Channel/Link carrier.** The earlier
prerequisite failure at upstream revision
`40fa628809d57140180c1c833559ab96fec992c1` remains useful historical evidence:
that revision's Channel really was an empty shell. The fork
`git@github.com:749/forks-microReticulum.git`, branch `feature/channel`, revision
`c6d2bbd485deb309f47f86dd70573663bc46f0f2` supplies the missing implementation
and interoperates with reference RNS 1.4.2.

The ESPHome carrier now keeps stock `APIConnection` semantics and adapts its
messages to a bounded byte-record stream over Buffer. On physical ESP-NOW it
passed Hello, entity discovery, subscriptions, initial and changed state,
deduplication, ten ordered switch commands, a 1,004-byte logical protobuf body,
and recovery from one injected Channel DATA loss. Raw Buffer transferred 5,140
bytes bidirectionally and byte-exactly.

A corrected two-node run kept distinct Links open concurrently to both attached
D1 minis. Each node accepted a separate 1,004-byte body, returned 25/25 pings,
and executed 10/10 ordered switch commands. Destination and Buffer routing had
zero cross-dispatch, while the shared modem reported zero queue drops and zero
TX callback failures.

Endurance passed 1,000 and 10,000 mixed operations. The final run delivered
9,920/9,920 pings, 80/80 switch operations and 39/39 large bodies with zero
loss, duplicate, ordering error, disconnect, modem queue drop or TX callback
failure in 1,192.920 seconds. ESP8266 static RAM is 51,772 bytes; minimum heap
was 3,984 bytes and sampled free heap recovered above 11 KiB between bursts.
The sustainable qualification batch is 17 ordinary records; exploratory
64-record bursts exceeded the constrained admission/heap envelope and are
retained as negative evidence.

Reference Buffer's optional bzip2 compression is not negotiated and the
constrained MCU omits bzip2, so Linux uses the uncompressed RawChannelWriter
path. Production no longer installs standalone-Packet exact-wire retry or
duplicate-proof replay; Channel owns those semantics. The modem, ESP-NOW
framing, shared-interface architecture, and optional Transport roles remain
unchanged and compile-regressed. Full protocol and log details are in
[`docs/channel-qualification.md`](docs/channel-qualification.md).

| ESPHome carrier comparison      |            Standalone Packet | Buffer / Channel / Link |
| ------------------------------- | ---------------------------: | ----------------------: |
| ESP8266 flash                   |                    642,685 B |   671,897 B (+29,212 B) |
| ESP8266 static RAM              |                     40,768 B |    51,772 B (+11,004 B) |
| maximum tested logical API body |                        379 B |                 1,004 B |
| functional Native API           |                         PASS |                    PASS |
| carrier endurance               |                      not run |      10,000/10,000 PASS |
| reliability owner               | manual Packet receipt/replay |                 Channel |

The Channel carrier costs materially more constrained RAM, but it removes the
379-byte logical-message ceiling and replaces application-specific reliability
with the standard connected Reticulum layer. Its measured 3,984-byte minimum
heap is therefore an explicit operating margin, not an extrapolation from the
older build.

### Current answers to the continuation questions

1. **Receive/decrypt from another node: YES.** Exact eight-byte plaintext verified.
2. **Standalone encrypted-packet proofs: YES.** An 83-byte proof validates without Links.
3. **Wake → send → proof at 160 MHz: about 0.9 s** from application-entry timing;
   send-to-proof itself averages about 0.51 s. A GPIO/current trace is still needed
   for reset-edge and energy measurements.
4. **Repeated operation: YES, 1,000/1,000. Deep-sleep endurance: NOT YET TESTED.**
5. **143-byte budget sufficient: YES** for a representative five-state protobuf
   batch of roughly 54 bytes.
6. **Minimal ESPHome + endpoint heap: 35,840 bytes** after encrypted send;
   largest block 35,424 bytes.
7. **ESPHome Native API reuse without TCP: requires a small core seam.** The
   message codecs are already independent, while `APIConnection` contains the
   reusable semantics but constructs a socket-backed helper and depends on the
   TCP-owning `APIServer`.
8. **ESPHome practical: YES** on the measured 4 MB D1 mini; 1 MB ESPHome flash
   layout and update strategy still need a dedicated build.
9. **Remove lwIP: NO current justification.** About 27.5 KB of named lwIP/IP code
   remains, but removing it requires Arduino/SDK glue work and heap is already healthy.
10. **Continue with architecture B:** preserve `APIConnection` behind an
    injected, packet-oriented message transport; do not implement a second API
    around generated protobuf classes.

### Earlier ESP-NOW two-frame framing result

**Historical outcome D — header on every fragment.** At this stage, no marker
outside the application body had yet been proven. The later source-MAC-role
hardware experiment superseded that conclusion on ESP8266. The ambiguity
analysis remains valid for an implicit, unmarked byte stream.

The host-tested robust fallback uses a two-byte self-describing header on every
frame, carries 248 RNS bytes per frame, and handles up to 496 bytes in two
transmissions; 497–500 bytes need three. A first-header-only comparison reaches
498 bytes in two frames but cannot reject orphan continuations at the transport
boundary, so it is not recommended for public use. See
[`docs/espnow-framing.md`](docs/espnow-framing.md) for the wire format, boundary
table, error tests, portability analysis and radio-frame counts. No serial
devices were present for this experiment, so large-packet RF/proof and 1,000-run
hardware validation remained pending at that stage of the investigation.

### Source-MAC role hardware follow-up

The two connected D1 minis subsequently proved that ESP8266 can use supported
`wifi_set_macaddr(STATION_IF, ...)` calls to encode COMPLETE/START/CONT roles
without reinitializing ESP-NOW or rebuilding its destination peer. After avoiding
a discovered SoftAP-MAC collision, 3,000/3,000 alternating role transmissions
succeeded; switch latency was 18–359 us (mean 221.6 us), and the receiver saw
zero wrong MACs, payloads, lengths or queue drops.

A genuine 483-byte encrypted Reticulum packet traveled as exactly 250 + 233,
decrypted byte-exactly and returned a valid standalone proof. A synthetic
500-byte maximum traveled as exactly 250 + 250 and reassembled byte-exactly,
with zero payload adaptation bytes. Detailed logs and limitations are in
`docs/espnow-framing.md`. This upgrades the scheme to an **ESP8266-proven
prototype**. A subsequent 20-minute-window endurance run completed 1,000/1,000
fragmented Reticulum transactions and standalone proofs with zero failures.
ESP32 portability remains incomplete, so the 2-byte header is still the
cross-platform production fallback.

#### Fragmented source-MAC endurance run

At 160 MHz, the sender constructed 1,000 genuine encrypted SINGLE packets. Each
had a 383-byte plaintext and a 483-byte raw Reticulum representation, mapped to
exactly two ESP-NOW payloads of 250 and 233 bytes. It waited for both MAC
callbacks and a valid standalone proof before beginning the next transaction.

| Result                                    |                    Measurement |
| ----------------------------------------- | -----------------------------: |
| Proven transactions                       |                  1,000 / 1,000 |
| Failures                                  |                              0 |
| Physical data frames / positive callbacks |                  2,000 / 2,000 |
| Valid standalone proofs                   |                          1,000 |
| Total runtime                             |                      760.345 s |
| Proof latency min / mean / max            | 576.440 / 592.630 / 638.358 ms |
| Mean two-frame transport latency          |                      26.477 ms |
| Minimum sender free heap                  |                       32,216 B |
| Final sender free heap                    |                       34,568 B |
| Final largest block                       |                       32,992 B |
| Final fragmentation                       |                             5% |

Checkpoint free heap was 33,736 bytes at every 100-transaction interval. There
was no negative ESP-NOW callback, reset, watchdog message, orphan continuation,
or progressive heap decline. The receiver log contains 1,022 valid deliveries
because capture began before the sender's controlled reset; the reset-delimited
sender log contains exactly the requested 1,000 transactions. Raw logs are
`results/logs/mac-role-rns-endurance-sender-1000-20260814.log` and
`results/logs/mac-role-rns-endurance-receiver-1000-20260814.log`.

### Identity-derived ESP-NOW addressing and transport layering

The current implementation derives the hop-local logical MAC from the
canonical 64-byte Reticulum public identity (`X25519 public || Ed25519 public`).
It hashes the 33 ASCII bytes `esphome-reticulum/espnow-mac/v1`, without a NUL,
followed immediately by those public bytes using SHA-256. The first six digest
bytes form the initial MAC; `(mac[0] & 0xfc) | 0x02` forces locally administered
unicast addressing, and `mac[5] &= 0xfc` reserves the final two bits. Roles are
`00` COMPLETE, `01` START, `10` CONTINUATION and `11` RESERVED. This leaves 44
effective logical-peer bits.

Private material is deliberately excluded: implementations reproduce an
address from public identity material while private keys remain confined to
Identity signing and decryption. Clearing the final two bits recovers the
COMPLETE/canonical peer from any role alias, allowing an immediate reverse
proof. Different public identities that collide in the 44-bit namespace are
rejected during bounded peer registration; there is no random fallback or
silent merge. Identity rotation intentionally rotates the physical address.

```text
Reticulum Transport / packet routing
            |
    complete RNS packet
            |
      EspNowInterface
            |
hop-local COMPLETE/START/CONT framing
            |
         ESP-NOW
```

Reassembly produces an ordinary complete RNS packet before invoking Reticulum,
and the same outgoing method frames locally originated or forwarded packets.
Thus **ESP8266 leaf operation is proven**, and **ESP8266 MAC-role ESP-NOW
transport is proven**. **ESP8266 Reticulum Transport/relay mode is not yet
resource- or hardware-tested, but is deliberately not architecturally
restricted.** Role aliases identify the immediate physical sender on one hop;
they do not preserve an original sender address through a relay.

#### Explicit addressing answers

1. The input is exactly 64 canonical bytes: raw X25519 public key followed by
   raw Ed25519 public key, as returned by `Identity::get_public_key()` and used
   in Reticulum announces.
2. Private keys are neither needed nor accepted; public reproducibility and key
   isolation are protocol requirements.
3. The domain is exactly `esphome-reticulum/espnow-mac/v1`, 33 ASCII bytes with
   no terminating NUL.
4. SHA-256 hashes `domain || public_identity`.
5. Digest bytes 0 through 5 initialize the 48-bit address.
6. `(mac[0] & 0xfc) | 0x02` forces unicast and locally administered bits.
7. Last-octet low bits encode COMPLETE/START/CONT as 0/1/2; 3 is reserved.
8. Forty-four effective hashed logical-peer bits remain.
9. Yes. Clearing the last two bits recovers COMPLETE from any role alias.
10. Yes. COMPLETE is restored on success, failure, abort and timeout; the
    hardware proof round trip demonstrates reverse reception.
11. Yes. Independent C++ and Python implementations match all three vectors.
12. Both D1 minis emitted the host-predicted derived aliases on hardware.
13. Yes. A genuine 483-byte encrypted packet decrypted and returned a valid
    standalone proof using derived aliases.
14. Yes. The identity-derived regression completed 1,000/1,000 proofs with zero
    failures, resets, orphan continuations, queue drops or progressive heap loss.
15. Unequal identities colliding on one logical MAC are rejected, never merged.
16. Different identities yield different addresses; restoring an identity
    deterministically restores its previous address.
17. Yes. The normative V1 specification and vectors are in
    `docs/espnow-framing.md`.

The identity-derived endurance regression took 760.547 seconds. Its proof
latency was 577.060/592.952/649.252 ms minimum/mean/maximum, mean two-frame
transport time was 26.243 ms, and the sender's minimum observed free heap was
31,432 bytes. Free heap at every 100-transaction checkpoint was exactly 32,952
bytes; the final largest block was 32,480 bytes. The sender recorded exactly
1,000 START frames, 1,000 CONTINUATION frames, 2,000 positive data callbacks and
1,000 proof frames. The receiver capture includes ten valid warm-up deliveries
before the sender's controlled run, hence its 1,010 successful reassemblies.
Raw logs are `results/logs/identity-derived-endurance-sender-1000-20260813.log`
and `results/logs/identity-derived-endurance-receiver-1000-20260813.log`.

## Reproducibility pins

| Item                   | Exact version                                                  |
| ---------------------- | -------------------------------------------------------------- |
| microReticulum         | `40fa628809d57140180c1c833559ab96fec992c1` (library 0.5.0)     |
| microStore             | `0f28567fe00ab8ab14624a34c2e9e0a000a44c46` (0.1.7)             |
| attermann/Crypto       | `984dc891330986c302a86c4e312d4f5abcc28359` (0.4.0)             |
| ArduinoJson            | 7.4.3                                                          |
| MsgPack                | 0.4.2; ArxContainer 0.7.0; ArxTypeTraits 0.3.2; DebugLog 0.8.4 |
| PlatformIO             | 6.1.19                                                         |
| espressif8266 platform | 4.2.1                                                          |
| ESP8266 Arduino core   | 3.1.2 (`framework-arduinoespressif8266` 3.30102.0)             |
| compiler               | xtensa-lx106-elf GCC 10.3.0                                    |
| linker                 | GNU ld/binutils 2.32                                           |

The initial unmodified upstream native17 build failed because `Memory.h` uses
fixed-width integer types without directly including `<cstdint>` under the host's
current GCC/header ordering. This is recorded as an upstream-health failure, not
silently treated as an ESP8266 result.

## Measured static results

`Flash` and `Static RAM` are PlatformIO's usage figures (the latter includes
additional reserved RAM sections). Named sections come from
`xtensa-lx106-elf-size -A`.

| Build                                   |   Flash | Static RAM | `.text` total | `.rodata` | `.data` | `.bss` | Runtime heap      |
| --------------------------------------- | ------: | ---------: | ------------: | --------: | ------: | -----: | ----------------- |
| bare ESP8266                            | 293,623 |     28,272 |       292,119 |     1,040 |   1,560 | 25,728 | hardware required |
| microR linked, unused                   | 293,723 |     28,300 |       292,219 |     1,060 |   1,560 | 25,736 | hardware required |
| Identity + Destination + packed packet  | 485,697 |     33,140 |       484,129 |     3,916 |   1,624 | 27,656 | hardware required |
| endpoint + ESP-NOW, exceptions + probes | 553,277 |     34,296 |       551,705 |     4,724 |   1,628 | 28,000 | 37,048 B minimum  |

The hardware run measured 43,464 bytes free at application entry, 39,968 after
Reticulum plus ESP-NOW initialization, 37,736 after encrypted packet packing,
and 37,048 after send returned. The final largest block was 36,912 bytes with
1% fragmentation. These figures comfortably exceed the 16 KB short-lived-node
heuristic for this one transaction.

Timing at 80 MHz was: 173.359 ms through Reticulum plus ESP-NOW initialization
(ESP-NOW alone 104.981 ms), 471.815 ms to restore a provisioned 64-byte private
identity, 0.198 ms to build the packet object, and 327.783 ms to pack/encrypt a
115-byte Reticulum packet. ESP-NOW enqueue took 0.520 ms. With no gateway at the
configured dummy MAC, the negative delivery callback arrived after 25.248 ms;
total application-entry-to-negative-callback time was 1,036.119 ms. This is not
a successful RF acknowledgement and must not be interpreted as one.

### CPU frequency and key-cache measurements

Firmware now emits `METRIC,cpu_freq_mhz,<value>` using
`ESP.getCpuFreqMHz()`. The original measurements ran at 80 MHz. A separate
PlatformIO profile set `board_build.f_cpu = 160000000L`; hardware reported
160 MHz. At 160 MHz, uncached identity restoration fell from about 471.9 ms to
238.860 ms and packet pack/encryption fell from about 327.8 ms to 163.903 ms.
ESP-NOW initialization changed little (about 105 ms), as expected for
radio/SDK-bound work. Minimum heap was 36,552 bytes.

An experimental upstream-compatible overload restores the 64-byte private key
together with its previously derived 64-byte public key. At 160 MHz this cut
identity restoration from 238.860 ms to 18.041 ms (92.4%). The resulting public
identity was byte-for-byte identical to the uncached result. Minimum heap was
35,960 bytes with the signing self-test retained through the transaction. The cached tuple must be generated and verified during secure
provisioning and stored with integrity protection; accepting attacker-supplied
cached public bytes would be unsafe. The firmware also performs an Ed25519
sign/validate self-test after restoration; hardware returned success (`1`).

### ESP-NOW peer and payload limit

A second D1 mini (`3c:61:05:cf:d1:54`) first ran a raw-frame peer on fixed channel 1.
The endpoint received a positive ESP-NOW MAC callback in 19.088 ms; the peer
received all 115 bytes, echoed them unchanged, and received its own positive
MAC callback. Directly invoking microReticulum from the Wi-Fi receive callback
caused a reset. Copying into a fixed 250-byte buffer and processing from the
Arduino loop fixed that context error. The echoed frame was then correctly
discarded by Reticulum's duplicate hash filter, so this test proves bidirectional
raw-frame transport but not yet receive/decrypt dispatch of a newly constructed
packet.

### Genuine receive/decrypt and standalone proof

The second D1 mini was then changed from an echo peer into a microReticulum
sender. It constructed a new encrypted SINGLE packet for the target's actual
destination hash (`aee695dea6f3629293e2ca87910627bb`). The target unpacked it,
matched the local destination, authenticated/decrypted it, and dispatched the
exact plaintext `0102030405060708`; `rx_success` was `1`. Receive parsing plus
crypto took 109.985 ms at 160 MHz. The lowest heap sampled inside the callback
was 36,688 bytes and its largest block was 35,920 bytes (3% fragmentation).

The first attempt exposed a filesystem-free initialization defect: an exception
while probing storage caused `Transport::start()` to leave its instance identity
unset, so `Transport::inbound()` returned before packet unpacking. The leaf now
supplies its provisioned identity to the Transport instance. This does not enable
transport mode and makes no wire-format or cryptographic change. A clean upstream
fix should make filesystem-free startup initialize mandatory in-memory state
without depending on storage probes.

With `PROVE_ALL`, the receiver generated an 83-byte standalone Reticulum proof
after successful application dispatch. The sender validated it and invoked its
receipt callback. Send-to-proof latency was 526.436 ms (reported RNS RTT 524 ms),
separate from the original packet's positive ESP-NOW MAC ACK at 19.155 ms. The
receiver's combined inbound decrypt and proof-generation path took 248.489 ms.
No Link, Resource, Channel, or fragmentation was required.

### Repeated-operation endurance

An automated one-boot run completed 1,000 transactions, each constructing and
encrypting a new eight-byte packet, sending it over ESP-NOW, receiving a MAC ACK,
receiving and validating a standalone Reticulum proof, and releasing temporary
objects before the next iteration. Results were **1,000 proofs, zero failures,
zero observed resets**. Proof latency was 492.039–550.542 ms, mean 507.408 ms;
total runtime was 673.805 seconds including startup and serial instrumentation.

At every 100-transaction checkpoint free heap was exactly 35,656 bytes. The
final idle heap was 36,488 bytes, largest block 34,704 bytes, and fragmentation
3%. There was no progressive heap decline or latency drift. Raw logs are split
between `results/logs/endurance-1000-proof-160mhz-20260813.log` and
`results/logs/endurance-1000-proof-160mhz-20260813-part2.log`; capture was resumed
without resetting after the execution wrapper stopped the first host process.

A hardware sweep packed genuine encrypted SINGLE-destination packets at useful
intervals and around the boundary. Payloads of 128 through 143 bytes produced
243-byte raw Reticulum packets. A 144-byte payload crossed the cipher-padding
boundary and produced 259 bytes. Therefore the measured maximum application
payload for this exact packet type over one 250-byte ESP-NOW frame is **143
bytes**. Other Reticulum header/destination/context types must be measured
separately rather than assuming the same limit.

The 1 MB and 4 MB endpoint images are byte-for-byte equal. The 1 MB board's
application limit is 761,840 bytes; the selected 4 MB layout limit is 1,044,464.
Thus the ESP-NOW endpoint uses 71.0% and 51.8%, respectively. A 1 MB dual-slot
OTA strategy is not credible with a 541 KB image, but wired updates remain fine.
The 4 MB class has ample room for safe OTA layouts.

## What was stripped

The profile disables filesystem use, provisioning, persistence of paths/known
destinations/hash lists, debug memory tracking, verbose Reticulum logging, and
transport mode. Tables are bounded to leaf-scale values. Resources, Channels,
and Links were not source-deleted; linker garbage collection decides what the
exercised packet endpoint retains. Exceptions remain enabled because upstream
uses them; security crypto was not removed or replaced.

The packed test payload is eight binary bytes representing a state message. A
SINGLE destination causes the normal microReticulum packet encryption path to
be linked and called. No JSON, MQTT, TCP, DHCP, DNS, mDNS, HTTP, Native API, AP
scan, authentication, or association exists in the ESP-NOW data path.

## Required patches and failures classified

| Failure                                                  | Class                              | Patch                                                                                                                          |
| -------------------------------------------------------- | ---------------------------------- | ------------------------------------------------------------------------------------------------------------------------------ |
| ESP8266 `StringSumHelper` is incomplete                  | Arduino architecture API           | omit two redundant overloads; `String` overload remains                                                                        |
| ESP8266 `Stream::read(buffer,size)` returns `int`        | dependency/API                     | conditional covariant signature in microStore                                                                                  |
| in-memory packet hash list instantiated with `PathStore` | minimal-profile bug                | use the selected `BytesStore` type                                                                                             |
| explicit `-flto` caused archive-plugin/link failure      | toolchain flag                     | removed; retained `-Os`, sections and GC                                                                                       |
| first hardware run aborted at `Transport::start()`       | ESP8266 exception runtime          | enabled `PIO_FRAMEWORK_ARDUINO_ENABLE_EXCEPTIONS`; removing `-fno-exceptions` alone selected the non-exception runtime library |
| receive processing reset in ESP-NOW callback             | architecture/context assumption    | callback copies at most 250 bytes into a fixed buffer; Arduino loop performs Reticulum parsing/crypto                          |
| filesystem-free start leaves Transport identity unset    | initialization/minimal-profile bug | provision leaf Transport identity explicitly; separate upstream startup fix remains                                            |

Patches are in `patches/`. No wire-format or cryptographic change was made.

## ESP-NOW interface

The current `MacRoleEspNowInterface` uses a fixed channel and deterministic
public-identity-derived COMPLETE/START/CONT source aliases. A complete raw
Reticulum packet up to 250 bytes is one COMPLETE frame; 251-500 bytes use START
and CONTINUATION with 250 plus the remaining 1-250 exact RNS bytes. Thus the
physical adaptation adds no payload bytes and a 500-byte frame uses exactly two
ESP-NOW v1 transmissions. Peers are addressed by their derived COMPLETE alias,
not a manually fixed MAC.

Incoming frames are copied in the ESP-NOW callback into a bounded queue. The
callback returns without invoking Reticulum. Polling from the Arduino main loop
decodes the hop-local role, reassembles when needed, and only then calls
`InterfaceImpl::handle_incoming()` with an ordinary complete RNS packet. This
preserves Reticulum framing for local delivery or later Transport forwarding;
there is no protocol translation.

This separation is required on ESP8266. The failed first implementation invoked
Reticulum parsing and crypto directly in the Wi-Fi callback and reset the board
when the echoed packet arrived. Deferring the same frame to normal loop context
eliminated that reset. The bounded queue/reassembly implementation has since
completed 1,000/1,000 identity-derived fragmented encrypted transactions and
proofs with no queue drops, orphan continuations, resets or progressive heap
decline. A genuine encrypted 483-byte frame passed as 250+233 and a synthetic
500-byte frame reassembled byte-exactly as 250+250. The two-byte header scheme
remains the generic cross-platform fallback until ESP32 source-role behavior is
validated separately.

## Identity persistence

Generating a new identity on each wake is unacceptable. The hardware test used
test-only compiled 64-byte private identity material with
`Identity::load_private_key()`; restoration succeeded but still took 471.815 ms,
apparently because public cryptographic objects are reconstructed. Production
firmware should provision unique material once into a
dedicated, checksummed flash sector and calls `Identity::load_private_key()` on
every wake. It avoids filesystem mount and repeated writes. RTC memory may cache
it for latency, but must not be the sole store because power loss clears it.
Compiling secrets into general firmware is acceptable only for per-device,
access-controlled provisioning images. Deterministic derivation is not adopted
without a protocol/security review.

## HARDWARE TESTS REQUIRED

1. Edit the gateway MAC/channel in `src/main.cpp`.
2. Build: `.venv/bin/pio run -e esp01_1m_espnow`.
3. Flash: `.venv/bin/pio run -e esp01_1m_espnow -t upload --upload-port /dev/ttyUSB0`.
4. Capture without overwriting prior runs, for example with PlatformIO monitor
   redirected to a timestamped file under `results/logs/`.
5. Confirm the `METRIC,*` records for boot, RNS init, Identity, Destination,
   packet pack/send, ESP-NOW MAC acknowledgement, minimum heap, largest block,
   fragmentation, and timings.
6. Repeat malformed, wrong-destination, authentication-failure, and duplicate
   rejection tests; successful genuine receive/decrypt and proof are complete.
7. Run at least 10,000 always-on exchanges while watching minimum heap, leaks,
   fragmentation, watchdog resets, and allocation failures.
8. Run 50–100 automated `ESP.restart()` cycles with an RTC counter, clearly
   distinguished from cold/deep-sleep wake testing.
9. Run 5–10 manual cold starts for this feasibility stage. For larger real
   deep-sleep endurance, wire D0/GPIO16 to RESET and automate 100 cycles before
   considering 1,000. Separate sensor stabilization from networking timings.

The current instrumentation samples around crypto operations rather than inside
every allocator call. The initial one-shot log is under `results/logs/`.
Repeated-operation and deep-sleep logs remain required before reliability can
be claimed. Positive RF delivery, genuine receive/decrypt, and standalone proof
have now been observed on hardware.

## ESPHome and fallback

ESPHome 2026.7.4 was measured with no Wi-Fi component, API, MQTT, web server,
captive portal, or OTA. The baseline (logger, uptime sensor, GPIO binary sensor,
deep sleep) is 270,059 bytes flash and 28,788 bytes static RAM. On hardware it
reported 51,560 bytes free heap, a 51,552-byte largest block, and 1%
fragmentation after setup.

The external-component experiment adds cached Identity, Destination, a genuine
encrypted SINGLE packet, and the fixed-channel ESP-NOW interface. At 160 MHz it
is 606,345 bytes flash and 34,712 bytes static RAM. After encryption/send it
reported 35,840 bytes free heap, a 35,424-byte largest block, and 2%
fragmentation. Crypto took 165.338 ms and component setup 358 ms. This exceeds
the 25 KB "excellent" ESPHome heuristic by more than 10 KB. The component is a
feasibility artifact, not yet a polished integration.

### ESPHome protobuf reuse

The generated messages remain transport-independent, but the useful reuse seam
is higher than `api_pb2`: ESPHome's final `APIConnection` contains generated
decode/dispatch, entity discovery, initial states, state and command conversion,
keys, subscriptions, services, and deduplicating batching. The as-shipped
`APIFrameHelper` is close to a message transport, but cannot be injected and
still has nonvirtual concrete-socket readiness, close, peer-name and TCP_NODELAY
operations. The generated `APIServerConnectionBase` is only a set of empty,
nonvirtual handler stubs; there is no independently reusable `ProtoService`.

A controlled ESP8266 build with uptime sensor, GPIO binary sensor and GPIO
switch measured the plaintext Native API at 289,707 bytes flash and 28,912 bytes
static RAM versus 268,115/28,788 without `api:`: a delta of 21,592 bytes flash
and 124 bytes static RAM. Noise raised the build to 373,223/30,316, a delta of
105,108/1,528 over the control. Runtime connection heap was not measured. This
shows the desired semantics are modest for the tested feature set, while Noise
is the avoidable cost.

Recommendation: add a small, generic ESPHome core seam that injects an ordered
API-message transport into `APIConnection`, makes batch capacity a transport
property, and permits the semantic controller/client hub to run without its TCP
listener. Reticulum then carries one or more existing encoded API messages as a
packet, with no socket stream and no second entity API. See
[`docs/esphome-native-api-reuse.md`](docs/esphome-native-api-reuse.md) for the
source map, decision matrix, coupling details and exact next proof.

### ESPHome Native API transport-reuse investigation

The architectural result is **reuse `APIConnection`; generalize its carrier**.
The lowest layer containing substantial Native API semantics is
`APIConnection` plus the `APIServer` controller/client hub. The highest cleanly
transport-independent layer today is only the protobuf codec, which is too low
to meet the no-duplication goal. Neither the current helper nor generated
service base is independently usable by an external component, and the concrete
ESP8266 `socket::Socket` alias cannot be subclassed into a Reticulum adapter.

The minimum maintainable change is an additive generic message-transport
injection point, transport-supplied batch MTU, and a way to register a client
without starting the TCP listener. This retains ListEntities,
InitialStateIterator, sensor/binary/switch publication, switch commands, entity
keys, subscriptions, service dispatch, generated type dispatch and existing
batch deduplication. It requires a small ESPHome core patch; an external
component alone can only use the protobuf fallback or carry a private shadow of
patched API sources. The former duplicates semantics and the latter is a fork in
disguise.

That generic seam is now proven by an isolated in-memory, message-oriented
transport. It injects an `APIFrameHelper` into the existing `APIConnection`,
registers it with the existing `APIServer` controller/client hub, and disables
only the TCP listener. It does not emulate a socket and contains no
Reticulum-specific ESPHome core code.

The host runtime proof passed Hello, ListEntities, SubscribeStates and the
existing InitialStateIterator, sensor and binary-sensor publication,
SwitchCommand plus the resulting SwitchStateResponse, and existing deferred
batching/deduplication. Entity keys, generated protobuf dispatch, entity lookup,
controller callbacks, and subscription state remain stock ESPHome behavior.
The fake carrier advertises a 128-byte message/batch limit, proving capacity is
a carrier property. The patch also correctly accepts valid empty protobuf
messages on a zero-overhead carrier.

The exact ESPHome 2026.7.4 patch changes five core files (86 insertions, 83
deletions). An identical Native API ESP8266 build measured 289,707 B flash and
28,912 B static RAM before the patch versus 290,451 B and 28,912 B after:
**+744 B flash and +0 B static RAM**. The full fake proof is 294,943 B flash /
27,744 B static RAM; its matching stock-entity control is 287,659 B / 27,640 B.
The host executable passed every semantic check. No serial device was present,
so the ESP8266 result is compile/link evidence, not a hardware-runtime claim.

The seam is ready for review. A remaining production cleanup is to stop
ESPHome's Python `api` component from unconditionally selecting network/socket
sources for an injected packet-only carrier. The real Reticulum transport is
deliberately not implemented in this proof.

### ESPHome Native API over Reticulum implementation status

The real embedded carrier is now implemented and compile-verified, but its
two-board hardware run is pending because no `/dev/ttyUSB*` or `/dev/ttyACM*`
device was visible during this run. This section therefore separates measured
compile results from hardware claims.

The carrier retains `APIConnection` and the `APIServer` controller/client hub.
It maps one or more existing encoded Native API messages into one encrypted
Reticulum SINGLE application payload using only this local envelope:

```text
uint16-le protobuf_body_length
uint16-le native_api_message_type
protobuf body
```

Records may repeat until the Reticulum payload ends. The standard microReticulum
500-byte MTU gives SINGLE packets an encrypted application MDU of exactly 383
bytes, so the carrier advertises a 383-byte batch capacity and a 379-byte maximum
individual protobuf body. This replaces the obsolete 143-byte one-ESP-NOW-frame
limit: MacRoleEspNowInterface transparently carries the resulting raw Reticulum
packet in one or two ESP-NOW v1 frames.

Transmission is asynchronous. A four-entry fixed payload queue decouples
`APIConnection` from crypto/radio time, only one Reticulum proof is outstanding,
and delivery, proof timeout, queue overflow and decode failure have separate
counters. No application ACK is added. Incoming Reticulum plaintext is bounded,
queued, record-decoded outside the ESP-NOW callback, and handed to the existing
generated API dispatcher.

The combined D1-mini build at 160 MHz measures 642,685 B flash and 40,768 B
static RAM. Mixed-platform hardware testing below now proves the functional
Native API paths. Long-run allocator measurements use the focused mixed RNS
endurance firmware; a dedicated 1,000-operation ESPHome-API endurance run is
still separate future work.

The TCP listener is disabled for the injected connection, and Native API Noise
is not configured. A source-selection experiment showed that simply removing
ESPHome's `socket` autoload is not currently valid: `APIFrameHelper` still owns
`APIOverflowBuffer` and socket header types, so compilation fails before linker
garbage collection. The working image therefore still compiles socket/network
sources even though this carrier never starts or uses a TCP listener. A proper
cleanup requires splitting the generic message helper from a socket-specific
helper base; it must not be represented as completed merely by hiding the
dependency in Python.

The controller harness sends Hello, ListEntities, SubscribeStates and
SwitchCommand records over genuine encrypted Reticulum, validates the returned
entity/state message types and keys, and checks sensor/binary batching plus the
switch state response. It has now run on the ESP32 against the ESP8266 ESPHome
node; those hardware results are recorded below.

## Mixed ESP32 / ESP8266 interoperability

### Hardware and software

The connected boards were detected rather than assigned by port name:

| Port           | USB bridge | Target             | Factory MAC         |     CPU |
| -------------- | ---------- | ------------------ | ------------------- | ------: |
| `/dev/ttyUSB0` | CP2104     | ESP32-D0WDQ6 rev 1 | `a4:cf:12:24:94:00` | 240 MHz |
| `/dev/ttyUSB1` | FT232R     | ESP8266EX D1 mini  | `3c:61:05:cf:d1:54` | 160 MHz |

The ESP32 used PlatformIO espressif32 6.12.0, Arduino-ESP32 2.0.17
(`framework-arduinoespressif32` 3.20017.241212), ESP-IDF 4.4.7 and Xtensa GCC
8.4.0. The ESP8266 retained PlatformIO espressif8266 4.2.1, Arduino core 3.1.2
and Xtensa GCC 10.3.0. Both used microReticulum 0.5.0 on channel 1. The mixed
v1 compatibility tests deliberately kept physical payloads at or below 250 B.

### Stage 1: generic fallback framing

The generic two-byte-per-frame header passed in both directions for raw lengths
1, 50, 248, 249, 300 and 500 bytes. All 12 reassemblies were byte-exact with
zero send failures, callback failures, queue drops or reassembly errors. The
500-byte case used three ESP-NOW transmissions: `250 + 250 + 6` physical bytes,
carrying `248 + 248 + 4` data bytes.

Genuine encrypted SINGLE packets then passed both ways at plaintext/raw sizes
8/115 and 383/483 bytes. The 483-byte packet used two fallback frames of
`250 + 237` physical bytes. Both receivers authenticated, decrypted and
dispatched both plaintexts byte-exactly, and all four standalone proofs were
validated. ESP32 pack time was 68.895--69.113 ms and proof latency
343.677--352.587 ms; ESP8266 pack time was 165.083--167.214 ms and proof
latency 353.437--359.513 ms. No Reticulum bytes changed across the hop.

### Stage 2: ESP32 source-MAC roles

Arduino-ESP32 exposes the supported `esp_wifi_set_mac(WIFI_IF_STA, mac)` and
`esp_wifi_get_mac()` APIs. With ESP-NOW already initialized, the ESP32 switched
among the same deterministic identity-derived aliases used by ESP8266:

| Device identity  | COMPLETE            | START               | CONT                |
| ---------------- | ------------------- | ------------------- | ------------------- |
| ESP32 controller | `e6:84:23:d9:9d:10` | `e6:84:23:d9:9d:11` | `e6:84:23:d9:9d:12` |
| ESP8266 node     | `96:6b:ec:65:f3:2c` | `96:6b:ec:65:f3:2d` | `96:6b:ec:65:f3:2e` |

The aliases matched the independent host derivation tool. ESP-NOW remained
initialized, its peer table remained valid, and both nodes continued receiving
at COMPLETE after transmitting START/CONT. In the functional run, ESP32 role
changes took 128--1,058 us and ESP8266 changes 17--967 us. Both directions
transported a genuine 483-byte raw encrypted packet as exactly `250 + 233`
with zero adaptation bytes, decrypted it and returned a valid proof.

The final endurance run performed 1,000 bidirectional application transactions:
500 sends and 500 receives on each board, alternating 8-byte direct and
383-byte fragmented plaintext, with one valid standalone proof per send.

| Endurance metric                   |                          ESP32 |                        ESP8266 |
| ---------------------------------- | -----------------------------: | -----------------------------: |
| sent / received / byte-valid       |                500 / 500 / 500 |                500 / 500 / 500 |
| valid proofs / timeouts            |                        500 / 0 |                        500 / 0 |
| queue drops / orphan continuations |                          0 / 0 |                          0 / 0 |
| minimum free heap                  |                      248,032 B |                       32,096 B |
| checkpoint largest block           |                      110,580 B |                     >=28,944 B |
| checkpoint fragmentation           |      not reported by ESP32 API |                         5--10% |
| proof latency min / mean / max     | 350.076 / 522.303 / 533.330 ms | 346.811 / 357.879 / 370.926 ms |
| physical transport mean            |                       6.957 ms |                       4.629 ms |
| MAC switch min / mean / max        |           121 / 394.4 / 993 us |            13 / 214.7 / 941 us |

The flat checkpoints and zero error counters show no progressive heap decline,
stuck reassembly, stuck proof state, reset or watchdog event. An earlier
test-harness run stopped at 999 transactions because its responder used the
received count instead of the sent count for the final response; this was an
off-by-one in the harness, fixed before the clean passing run, and is retained
in the raw logs rather than misclassified as a transport failure.

### Stage 3: ESPHome Native API over the mixed link

The ESP8266 ran ESPHome 2026.7.4 with the injected, stock `APIConnection`
semantic path and the existing Reticulum carrier. The ESP32 ran the existing
controller harness. Hardware passed Hello, ListEntities, SubscribeStates and
InitialStateIterator, sensor and binary-sensor publications, SwitchCommand and
SwitchStateResponse, entity keys, and existing batching/deduplication. Every
carrier packet was a genuine encrypted Reticulum packet and used standalone
proof delivery. No custom entity semantics or second protobuf dispatcher was
introduced. The tested combined ESP8266 image is 642,685 B flash / 40,768 B
static RAM; the ESP32 controller is 963,345 B / 48,108 B.

The carrier format remains unchanged: repeated `uint16-le body length`,
`uint16-le Native API type`, protobuf body records, with 383 B total batch and
379 B maximum single body. The run exercised small and representative batched
records; the separate 383-byte encrypted mixed-RNS test proves the physical
fragmentation boundary. A purpose-built malformed-record injection and an
ESP32-as-ESPHome-node orientation were not run.

### Mixed-platform conclusion

Mixed ESP32/ESP8266 Reticulum interoperability is hardware-proven in both the
portable `FALLBACK_HEADER` mode and zero-overhead `MAC_ROLE` mode. MAC-role is
therefore the preferred v1 framing for this tested ESP32-D0WDQ6/Arduino-ESP32
2.0.17 combination, while the self-describing two-byte header remains the
generic fallback for untested platforms and SDK variants. ESP8266 leaf operation
and hop-local framing remain proven; Reticulum Transport/relay mode remains
architecturally supported but untested.

### lwIP experiment

ESPHome already compiles `lwip_glue_stubs.cpp` when no networking component is
configured, but the Arduino/SDK link still retains 218 symbols matching TCP,
UDP, DHCP, DNS, IP, netif, or lwIP, totalling about 27,512 symbol bytes in both
the baseline and Reticulum images. Explicitly linking `ESP8266WiFi` for ESP-NOW
does not increase that named lwIP set. Removing the archive entirely would need
replacing Arduino/SDK radio glue and is unlikely to recover more than roughly
27 KB flash; runtime heap is already excellent. A maintained Arduino-core fork
is not justified at this stage.

The custom ESP-NOW leaf/ESP32 gateway fallback is not recommended yet: measured
microReticulum static cost over baseline is 247,098 bytes flash and 5,780 bytes
static RAM including ESP-NOW, which fits 1 MB. Only measured peak heap below
about 10 KB, unacceptable wake latency, instability, or the 250-byte interface
constraint for required traffic would justify category D.

## Linux-owned Reticulum / ESP32 modem stage

Linux-owned gateway mode is now implemented against pinned reference Reticulum
**1.4.2**. Linux owns the private identity, packet crypto, Destinations,
Transport, receipts, proofs and retry policy. The ESP32 modem receives only the
64-byte public identity and owns serial framing, fixed-channel broadcast
ESP-NOW, MAC_ROLE fragmentation/reassembly and physical counters. Its build
dependency graph contains WiFi only and no microReticulum library.

This ownership shift is optional. Existing embedded microReticulum profiles
remain legitimate, and `firmware/esp32-transport` is a dedicated standalone
Transport-enabled profile. It includes the exact modem `EspNowInterface`, owns
a compile/boot test identity, and has no Linux service dependency. Linux
ownership is preferred for a gateway, not required for all ESP32 devices.

### Host and static evidence

Twelve gateway tests pass for COBS/CRC boundaries, invalid input resynchronisation,
response correlation, public configuration, exact-wire retry and local proof
replay, including bounded retry of modem `QueueFull` only. Inspection of pinned RNS 1.4.2 confirmed that normal `Packet.resend()`
repacks encrypted packets and that its normal packet filter drops an identical
duplicate before proof regeneration. `retry_exact()` retransmits the already
packed object and asserts unchanged raw bytes/hash. `ProvenDuplicateReplay`
keeps bounded authenticated/proven history, suppresses duplicate application
dispatch and re-proves the identical packet. Both remain above the modem.

Current clean builds are:

| Profile                    |       Flash | Static RAM | Status                        |
| -------------------------- | ----------: | ---------: | ----------------------------- |
| ESP32 opaque modem         |   735,593 B |   49,304 B | compile + hardware functional |
| ESP32 embedded controller  | 1,025,353 B |   54,436 B | regression compile proven     |
| ESP32 standalone Transport |   951,441 B |   51,060 B | compile + boot proven         |

The modem removes **289,760 B flash** and **5,132 B static RAM** relative to the
current embedded-controller build (and 215,848 B / 1,756 B relative to the
standalone Transport image). On hardware after 20 live-RNS reset cycles it reported
254,920 B current and 252,676 B minimum free heap. The pre-shift embedded
controller's comparable setup log reported 241,560 B, a 13,360 B idle increase;
its qualified endurance minimum was 209,972 B, but that long-run workload is
not directly equivalent to this modem smoke. The standalone Transport boot
reported 249,548 B free heap.

### Hardware-functional A/B gates

The attached ESP32 was positively identified as factory MAC
`a4:cf:12:24:94:00`, flashed as the modem, configured from Linux with only the
controller public identity, and produced expected COMPLETE MAC
`e6:84:23:d9:9d:10`. ESP8266 B was identified as `8c:aa:b5:7b:db:35`.
Both FT232R adapters expose the same USB serial string, so their by-id aliases
are ambiguous; the verified by-path ports were used instead. A was positively
identified as `3c:61:05:cf:d1:54` and B as `8c:aa:b5:7b:db:35` before flashing.

Clean A and B runs each proved Linux→leaf plaintext 8/raw 115 and plaintext
383/raw 483, both on attempt one. Each leaf returned plaintext 383 and 8,
both authenticated,
dispatched once and proved. Modem counters recorded 17 TX frames, 17 RX frames,
zero callback failure, zero RX queue drop and balanced 764-byte opaque RNS TX/RX.
The 483-byte RNS packet necessarily used the normative 250+233 physical path.

Bidirectional deterministic proof loss also passed. B dropped its first proof;
Linux retransmitted the identical 115-byte DATA (same compact SHA), B did not
redispatch it and replayed proof. Linux then dropped its first proof for B's
483-byte response; B retried the exact packet hash/raw SHA, Linux recorded one
duplicate seen, one dispatch suppressed and one proof replay with exactly two
application dispatches total. Bidirectional deterministic DATA loss passed as
well: the first Linux DATA and first B response DATA were dropped, identical
attempt two delivered, and no duplicate application dispatch occurred.

Malformed hardware input covered bad CRC, truncated COBS, declared oversize,
garbage, unsupported version, unknown message and duplicate sequence. A valid
HELLO/STATUS resumed without reboot and radio TX stayed 0→0. An opaque 188-byte
reference-RNS ANNOUNCE also traversed the same interface with no queue drop.

A stricter recovery test kept one Linux RNS process alive for 20 modem resets.
Every cycle detected boot HELLO, reapplied channel/public identity, restored
COMPLETE MAC `e6:84:23:d9:9d:10`, and completed a newly proved encrypted A
delivery; queue drops were zero. Two independent functional RNS processes then
opened the still-powered modem in succession, each proving small/large traffic
both ways, explicitly covering Linux-process restart without modem reset.

### Mixed endurance

The corrected continuous A/B harness first passed 1,000 requests / 2,000
logical deliveries: attempts `986|13|1|0|0|0|0`, zero failure, timeout,
invalid, duplicate or wrong-destination dispatch, zero serial/radio queue drop,
and flat Linux RSS. This authorized the automatic 10,000 stage.

The 10,000 request run passed **20,000/20,000 logical DATA deliveries** in one
Linux RNS process over 9,536.391 seconds. Linux request attempts were
`9946|53|1|0|0|0|0`; there were zero final failures, response timeouts,
invalid payloads, duplicate application dispatches, wrong-destination frames,
serial inbound drops or modem queue drops. Linux RSS high-water was unchanged
at 379,384 KiB from start to finish. A and B each reported 5,000 sends,
receives, proofs and application dispatches, zero retry exhaustion and zero
duplicate application dispatch; final heap was 22,488 B and 23,600 B.
Reference RNS suppressed 9,918 redundant authenticated arrivals and replayed
proofs without redispatch.

One recoverable modem-busy response was logged near transaction 3,000 while
all logical delivery counters remained clean. The host now retries only modem
`QueueFull` for a bounded one-second window; other errors still fail
immediately. This is covered by host tests and post-fix functional/restart
hardware gates; the completed 10,000 process itself loaded the pre-fix client.

Evidence labels: gateway tests and retry semantics are **host-proven**;
Linux↔A/B traffic, loss/restart/malformed recovery and ANNOUNCE opacity are
**hardware-functional**; 1,000 and 10,000 mixed Linux qualifications are
**endurance-proven**; the Transport relay is **compile- and boot-proven**.
Relay multi-hop forwarding remains intentionally unqualified for the next
milestone.

## Broadcast ESP-NOW shared-medium experiment

### Three-node hardware evidence: raw COMPLETE and MAC_ROLE fragmentation

On 2026-08-14 the attached boards were detected by USB bridge, chip probe and
factory MAC rather than assumed from tty numbering:

| Port           | Bridge                                | Chip               | Factory MAC         |
| -------------- | ------------------------------------- | ------------------ | ------------------- |
| `/dev/ttyUSB0` | CP2104 `10c4:ea60`, serial `01B96197` | ESP32-D0WDQ6 rev 1 | `a4:cf:12:24:94:00` |
| `/dev/ttyUSB1` | FT232R `0403:6001`                    | ESP8266EX          | `3c:61:05:cf:d1:54` |
| `/dev/ttyUSB2` | FT232R `0403:6001`                    | ESP8266EX          | `8c:aa:b5:7b:db:35` |

The raw three-role harness used channel 1 with no AP association and broadcast
destination `ff:ff:ff:ff:ff:ff`. It completed the first acceptance gate:
ESP32 -> both ESP8266s, ESP8266 A -> ESP32 plus B, and ESP8266 B -> ESP32 plus
A all delivered 1, 50 and 250 byte COMPLETE frames byte-exactly. Every observed
source MAC was the expected identity-derived COMPLETE alias; all three final
counters reported six valid remote COMPLETE frames and zero queue drops.

The same hardware then sent a synthetic 500-byte pattern from each board. Each
send appeared physically as exactly START 250 followed by CONT 250, with no
payload adaptation bytes. Both other listeners reconstructed each packet
byte-exactly through the fixed four-slot, canonical-source-keyed reassembler.
COMPLETE restoration succeeded on all three senders. No receiver reported an
orphan continuation, abort, timeout, bad payload or queue drop. This is
three-node hardware proof of sequential broadcast MAC_ROLE fragmentation; the
explicit overlapping A/B START interleaving, encrypted Reticulum destination
filtering/proofs, and endurance comparison remain pending.

Raw logs are `results/logs/broadcast-3node-raw-20260814-run2.log` and
`results/logs/broadcast-3node-fragmentation-20260814.log`.

### Three-node hardware evidence: true source-interleaved reassembly

The interleaving acceptance harness was then run on the same detected hardware
and channel. Every callback still copied only bounded radio metadata and bytes;
reassembly and validation ran from `loop()` context. Payload patterns include a
source- and packet-specific byte value, so a continuation from the wrong source
cannot validate accidentally.

The ESP32 captured all required reassembly cases:

| Physical order observed at ESP32   | Result                                                                                 |
| ---------------------------------- | -------------------------------------------------------------------------------------- |
| `A_START, B_START, A_CONT, B_CONT` | `active=2`, then exact A 500 B with one B slot remaining, then exact B 500 B           |
| `A_START, B_START, B_CONT, A_CONT` | `active=2`, then exact B 500 B with one A slot remaining, then exact A 500 B           |
| `A_START, B_COMPLETE, A_CONT`      | B's exact 50-byte COMPLETE arrived while `active=1`; A then reassembled to exact 500 B |

The first row is visible in the stage-2 and stage-3 ESP32 captures; the second
and third are together in the stage-3 ESP32 capture. The A/B logs independently
show their own callback-successful START/CONT transmissions and COMPLETE MAC
restoration. The full stage-3 result has no bad reconstructed payload in the
captured paths, no source mixing, and no reported queue drop. This is
**hardware-functional** evidence for bounded simultaneous source-keyed MAC_ROLE
reassembly. It is not an encrypted Reticulum, proof, or endurance result.

The initial harness run deliberately remains preserved as evidence of two test
issues: its first continuation timing exceeded the 250 ms test timeout, and an
ESP8266 B flash image subsequently entered a `flash_data_check` reset loop.
Reflashing B restored normal boot. The schedule was corrected to 50--150 ms
between overlapping START/CONT frames before the passing runs. Raw evidence is
under `results/logs/broadcast-3node-interleaving-20260814-stage2-*.log` and
`results/logs/broadcast-3node-interleaving-20260814-stage3-*.log`; failed and
partial captures are retained alongside them.

## Encrypted broadcast reliability and proof-driven retry

### Hardware and identity gate

The reliability work used channel 1 and the following verified hardware map:

| role             | serial device  | factory MAC         | Reticulum destination              | COMPLETE MAC        |
| ---------------- | -------------- | ------------------- | ---------------------------------- | ------------------- |
| ESP32 controller | `/dev/ttyUSB0` | `a4:cf:12:24:94:00` | `cc2ff96ae486eeda8b6e6d5e0b20dd17` | `e6:84:23:d9:9d:10` |
| ESP8266 A        | `/dev/ttyUSB1` | `3c:61:05:cf:d1:54` | `885c5e8046967bd1b7ec4284536acf7e` | `96:6b:ec:65:f3:2c` |
| ESP8266 B        | `/dev/ttyUSB2` | `8c:aa:b5:7b:db:35` | `c1f9a9751517544ba902b9c9c1be6d51` | `0a:62:f2:56:fd:c8` |

Boot-time checks log all configured 64-byte public identities, destination
hashes and derived COMPLETE aliases on every environment. In particular, A is
`fd48f23ef47e1f185f29f0d186c2d89702dc4dc60f967551393de7cf85560739066e89d8bdd6c0db8d82e0b204e6d9db2671f080d710fa96c30cb4cb0936b33d`
and B is
`816491a044f014012f17c0bb59323f4676024ea21e0d2bb000c43a6f4fedd41c1bf2e6d4cbf91c7d7918b3c1522859fb683d299006d8c95915b905c22e495f08`.
The explicit A-versus-B identity, destination and COMPLETE-MAC inequalities all
evaluate true. Factory-MAC difference was not used as a proxy for this result.
Raw evidence is in `identity-gate-20260814-{esp32,a,b}.log`.

### Single-copy loss and rejected physical duplication

One physical copy is not reliable delivery. The original 20-request smoke sent
all 20 controller packets but received only 17 proofs and logged three proof
timeouts. Increasing the receive callback ring to 16 did not cure the loss: a
captured run stopped after 16 sends with 12 proofs, three proof timeouts and
three controller leaf-response timeouts. A 500 ms controller guard likewise
stopped after 16 sends with 14 proofs and three leaf-response timeouts. Positive
local ESP-NOW callbacks were present in these failures, proving they do not mean
that the remote Reticulum destination received the packet.

Unconditional two-copy transmission made the controller smoke reach 20/20
proofs, but A dispatched 13 application packets for ten expected and B
dispatched 14. Source inspection establishes Case A: the interface copied one
already-packed packet into `_tx` and replayed that exact buffer; the harness did
not create or encrypt a second Packet. The result exposed inadequate
duplicate/proof integration rather than different ciphertext from two logical
packet constructions. Two-copy mode is retained only as historical diagnostics
and is not the default.

### Pinned microReticulum behavior

`PacketReceipt` holds the sent packet hash, timeout state and delivery/timeout
callbacks; proofs conclude receipts by validating against that hash.
`Packet::resend()` exists, but for an encrypted packet it invokes `pack()` and
obtains fresh ciphertext and a different packet hash. The current Python
reference implementation has the same repacking behavior. It is not an exact-
wire retry primitive.

Inbound duplicate filtering occurs before local destination dispatch and before
automatic proof generation. The pinned implementation therefore discarded a
byte-identical duplicate without redispatching it, but also without regenerating
the proof. That is safe against repeated application execution but cannot
recover when the original DATA arrived and only its proof was lost.

The isolated `microReticulum-proof-retry.patch` makes the smallest integration
change used here:

- `Destination::receive()` reports whether authentication/decryption and local
  delivery succeeded;
- `Packet::receipt_resend()` sends the already-packed bytes and creates a fresh
  receipt for the unchanged packet hash, separate from `resend()`;
- Transport retains a bounded history of locally authenticated and proven DATA
  packets;
- a matching retry is recognized before the shorter general hash history,
  suppresses application redispatch, and regenerates proof from the same local
  destination.

The ordering point matters. A failed intermediate 1,000-run showed that a
delayed old packet could outlive the general 16-entry hash history. Checking the
local proven history only after the general filter then permitted redispatch.
The final implementation checks authenticated-local history first. Non-target
nodes never acquire such an entry and generate no proof.

### Retry policy and deterministic acceptance

Normal DATA uses one physical transmission per required MAC_ROLE frame. A
receipt waits three seconds for proof. Timeout schedules another transmission
of the identical packed bytes after 100 ms plus deterministic 0--40 ms jitter.
The accepted 1,000-run bound was five total attempts. Three attempts were the initial
experimental policy, but one controller packet and one leaf response exhausted
that bound during a preserved failed run; a later successful run needed attempt
four for controller-to-B fragmented DATA. An initial 10,000-run qualification
then required attempt five by transaction 718, leaving no tail margin. The final
long-run bound is therefore seven attempts with a 30-second controller leaf-
response window. This remains finite and configurable; attempts occur only
after missing Reticulum proofs.

Controlled hooks drop complete Reticulum DATA or PROOF transmissions above
framing; they do not synthesize radio acknowledgements. Hardware acceptance
covered:

| case              | direction/payload                          | result                                                                          |
| ----------------- | ------------------------------------------ | ------------------------------------------------------------------------------- |
| DATA lost         | controller→A, 8-byte plaintext / 115 raw   | identical attempt 2; one A dispatch; proof success                              |
| DATA lost         | controller→B, 383-byte plaintext / 483 raw | identical attempt 2; one B dispatch; proof success                              |
| DATA lost         | A→controller, 383 / 483                    | identical attempt 2; one controller dispatch; proof success                     |
| DATA lost         | B→controller, 8 / 115                      | identical retry; one controller dispatch; proof success                         |
| PROOF lost        | controller→A and controller→B              | target suppressed duplicate DATA and replayed proof; one dispatch               |
| PROOF lost        | A→controller and B→controller              | controller suppressed duplicate DATA and replayed proof; one dispatch           |
| all attempts lost | controller→A small                         | seven identical attempts exhausted; transaction 2 and later transactions worked |

Every retry log includes transaction ID, Reticulum packet hash, raw length,
eight-byte SHA-256 prefix, attempt and an identical-byte assertion. All forced
cases finished with zero duplicate application dispatch. Relevant evidence is
under `retry-data-loss*`, `retry-proof-loss*`,
`retry-reverse-loss-matrix*`, and `retry-exhaustion-v3*` (the earlier
five-attempt `retry-exhaustion-v2*` evidence is retained as history).

### Real-radio smoke and 1,000-request endurance

The clean single-copy smoke completed 20/20 controller requests. One natural
proof loss required attempt 2; all other requests completed on attempt 1. The
controller and both leaves reported zero retry exhaustion and zero duplicate
application dispatch.

The accepted endurance run completed 1,000 controller requests and 1,000
independently proven leaf responses. Thus it contains 2,000 successful DATA
deliveries, not 2,000 physical attempts. Aggregate DATA attempts were 2,140:

| attempt | successes | percent of 2,000 DATA deliveries |
| ------: | --------: | -------------------------------: |
|       1 |     1,874 |                           93.70% |
|       2 |       113 |                            5.65% |
|       3 |        12 |                            0.60% |
|       4 |         1 |                            0.05% |
|       5 |         0 |                            0.00% |

There were zero exhausted transactions and zero application duplicates. An
independent scan of every `(origin, sequence)` dispatch found 1,000/1,000
unique controller receives, 500/500 on A and 500/500 on B. Destination payload
validation failures, queue drops, orphan continuations, slot exhaustion,
oversize, RESERVED frames, callback failures, callback timeouts and resets were
all zero. Reassembly timeouts were 3 / 8 / 80 on controller / A / B; these are
incomplete physical START/CONT receptions discarded before Reticulum and were
recovered by retry, with no cross-source corruption.

Direction and size split:

| DATA direction | plaintext/raw |       attempt-1 |  later attempts | logical latency mean |
| -------------- | ------------: | --------------: | --------------: | -------------------: |
| controller→A   |       8 / 115 | 495/500 (99.0%) |   4 / 1 / 0 / 0 |             389.9 ms |
| controller→B   |     383 / 483 | 422/500 (84.4%) | 67 / 10 / 1 / 0 |             937.0 ms |
| A→controller   |     383 / 483 | 493/500 (98.6%) |   7 / 0 / 0 / 0 |             425.4 ms |
| B→controller   |       8 / 115 | 464/500 (92.8%) |  35 / 1 / 0 / 0 |             598.5 ms |

“Later attempts” lists attempt 2 / 3 / 4 / 5. Logical latency includes each
three-second proof timeout and retry backoff, rather than only the final
attempt's proof RTT. Aggregate logical latency was 346.8 ms minimum, 663.5 ms
mean and 9,719.0 ms maximum. Controller minimum/final heap was 210,240 / 210,816
bytes. A minimum/final heap was 22,088 / 22,512 bytes; its lowest captured
largest block was 18,760 bytes and maximum checkpoint fragmentation was 15%.
B minimum/final heap was 23,336 / 23,624 bytes. None showed progressive
free-heap decline. Raw logs are
`retry-endurance-1000-v4-20260814-{esp32,a,b}.log`.

### 10,000-request qualification

The final seven-attempt qualification completed 10,000/10,000 controller
requests and 10,000/10,000 independently proven leaf responses. It therefore
proves 20,000 logical DATA deliveries. Those deliveries required 21,256 DATA
attempts, for a mean of 1.0628 attempts per logical DATA packet:

| successful attempt | deliveries | percent |
| -----------------: | ---------: | ------: |
|                  1 |     18,897 | 94.485% |
|                  2 |        972 |  4.860% |
|                  3 |        110 |  0.550% |
|                  4 |         20 |  0.100% |
|                  5 |          1 |  0.005% |
|                  6 |          0 |  0.000% |
|                  7 |          0 |  0.000% |

Retry exhaustion and duplicate application dispatch were both zero. An
independent raw-log scan found exactly 20,000 unique `(origin, sequence)`
dispatches: 10,000 at the controller, 5,000 at A and 5,000 at B, with zero
repeated keys. The interface emitted 32,169 physical DATA frames and 20,312
proof frames (including 312 duplicate-proof replays), or 52,481 ESP-NOW frames
in total. This is not 52,481 application transactions and does not include any
ESP-NOW acknowledgement frame.

Direction and size remained asymmetric:

| DATA direction | plaintext/raw |            attempt 1 | attempts 2 / 3 / 4 / 5 / 6 / 7 | mean attempts | logical latency mean |
| -------------- | ------------: | -------------------: | -----------------------------: | ------------: | -------------------: |
| controller→A   |       8 / 115 | 4,927/5,000 (98.54%) |         73 / 0 / 0 / 0 / 0 / 0 |        1.0146 |             398.8 ms |
| controller→B   |     383 / 483 | 4,295/5,000 (85.90%) |      594 / 91 / 19 / 1 / 0 / 0 |        1.1674 |             897.3 ms |
| A→controller   |     383 / 483 | 4,926/5,000 (98.52%) |         72 / 2 / 0 / 0 / 0 / 0 |        1.0152 |             429.1 ms |
| B→controller   |       8 / 115 | 4,749/5,000 (94.98%) |       233 / 17 / 1 / 0 / 0 / 0 |        1.0540 |             537.0 ms |

The controller-to-B fragmented path is significantly worse than
controller-to-A small traffic; fragmentation alone is not the full cause,
because A-to-controller fragmented traffic is almost as reliable as the best
small direction. B-to-controller small traffic is also worse than
A-to-controller fragmented traffic, confirming a board/direction RF
asymmetry. Bounded retry recovered every observed loss.

Policy-adjusted logical latency, including each three-second proof timeout and
nominal retry backoff, was 346.9 ms minimum, 565.5 ms mean and 12,762.2 ms
maximum. Final-attempt proof RTT alone was 272.0--505.8 ms with a 369.6 ms
mean. Controller minimum/final heap was 209,972 / 210,952 bytes, A was
22,064 / 22,488, and B was 23,312 / 23,600. There was no progressive heap
decline, reset, watchdog, allocation failure, queue drop, orphan continuation,
slot exhaustion, source mixing, callback failure or callback timeout.
Reassembly timeouts were 13 / 116 / 651 on controller / A / B; each represented
an incomplete physical fragment pair discarded before Reticulum and recovered
end-to-end. Raw logs are
`retry-endurance-10000-v2-20260814-{esp32,a,b}.log`.

The final exhaustion profile deliberately dropped all seven byte-identical
attempts of transaction 1. It logged one bounded exhaustion, then completed
transactions 2--20 with 19 application dispatches and zero duplicates. This
proves the final configured bound cleans up receipt state and permits the next
transaction to proceed. Raw logs are
`retry-exhaustion-v3-20260814-{esp32,a,b}.log`.

### Broadcast versus unicast and recommendation

| measurement                                   |  MAC_ROLE unicast baseline | MAC_ROLE broadcast + RNS retry |
| --------------------------------------------- | -------------------------: | -----------------------------: |
| logical DATA deliveries                       |                      1,000 |                         20,000 |
| logical successes / final failures            |                  1,000 / 0 |                     20,000 / 0 |
| first-attempt success                         |              100% observed |                        94.485% |
| mean DATA attempts                            |                     1.0000 |                         1.0628 |
| duplicate application dispatch                |                          0 |                              0 |
| proof timeouts / retry exhaustion             |                      0 / 0 |                      1,256 / 0 |
| final-attempt proof RTT mean                  | 440.1 ms weighted baseline |                       369.6 ms |
| policy-adjusted logical latency mean          |          same as proof RTT |                       565.5 ms |
| queue drops / hard reassembly errors / resets |                  0 / 0 / 0 |                      0 / 0 / 0 |
| ESP32 minimum heap                            |                  248,032 B |                      209,972 B |
| ESP8266 minimum heap                          |                   32,096 B |         A 22,064 B; B 23,312 B |

The broadcast mode consumes more RAM in this instrumented three-node harness
and has a retry-driven latency tail, especially controller-to-B. Nevertheless,
it achieved complete end-to-end delivery with bounded retry, exactly-once
application dispatch, healthy resources, and only one semantic destination
proving each broadcast. On the tested ESP32/ESP8266 platforms, **MAC_ROLE
broadcast with Reticulum proof-driven retry is therefore the preferred ESP-NOW
v1 physical mode**. MAC_ROLE unicast remains the known-good diagnostic mode and
fallback. The seven-attempt bound is experimental policy rather than wire
protocol law; deployments should expose it and reassess it for their RF
environment.
