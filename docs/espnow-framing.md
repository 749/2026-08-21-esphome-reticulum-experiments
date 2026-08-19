# ESP-NOW v1 framing experiment

Date: 2026-08-13. Target physical MTU: 250 bytes. Reticulum MTU in the
checked-out microReticulum commit is 500 bytes.

## Identity-derived ESP-NOW addressing, version 1 (normative)

The key words MUST, MUST NOT, SHOULD and MAY in this section are normative.

### Canonical input and hash

The derivation input MUST be the canonical 64-byte Reticulum public identity:
the 32 raw X25519 public-key bytes followed by the 32 raw Ed25519 public-key
bytes. This is microReticulum's `Identity::get_public_key()` representation and
the identical 64-byte value carried by Reticulum announces and accepted by
`Identity::load_public_key()`. Implementations MUST NOT hash private keys,
Destination hashes or names, factory Wi-Fi MACs, hexadecimal text, C/C++ object
memory, or a terminating NUL.

An implementation MUST compute:

```text
digest = SHA-256(
    ASCII("esphome-reticulum/espnow-mac/v1") || public_identity_64_bytes
)
```

The domain-separation string is exactly 33 ASCII/UTF-8 bytes. There is no
delimiter and no NUL terminator.

### Logical MAC and roles

The first six digest bytes become the initial MAC bytes. Implementations MUST
then perform these operations in order:

```text
mac = digest[0:6]
mac[0] = (mac[0] & 0xfc) | 0x02  # local=1, multicast=0
mac[5] = mac[5] & 0xfc           # canonical logical/COMPLETE address
```

The two low bits of the final octet encode physical-frame role:

```text
00 COMPLETE
01 START
10 CONTINUATION
11 RESERVED
```

RESERVED MUST NOT be transmitted by V1 and MUST be rejected on receipt. The
role alias is `(logical[5] & 0xfc) | role`. A receiver obtains the role as
`source_mac[5] & 0x03` and recovers the logical peer by clearing those same two
bits. Thus an immediate reverse packet or standalone proof can be addressed to
the recovered COMPLETE address without private material or prior identity
resolution.

The four forced/reserved bits leave 44 effective logical-peer identity bits.
This is suitable for the intended local ESP-NOW collision domain, not a global
uniqueness guarantee. A bounded peer registry MUST retain enough canonical
public identity material to detect when two different identities map to the
same logical MAC. Such a registration MUST fail clearly; implementations MUST
NOT merge peers or choose a hidden random fallback. Implementations SHOULD also
reject conflicts with active local interface addresses. Identity rotation
intentionally changes the ESP-NOW address and requires peer configuration to be
updated.

The COMPLETE alias is the canonical receive and configured peer address.
START/CONTINUATION are transient source roles only. A sender MUST restore its
COMPLETE address after the final fragment and on negative callback, callback
timeout, aborted send, or any early error after a role change.

### Shared-medium destination mode

`MAC_ROLE/BROADCAST` sends every physical frame to `ff:ff:ff:ff:ff:ff`; its
source remains the identity-derived COMPLETE, START or CONT alias. A required
SDK broadcast-peer entry is an implementation detail, not project peer routing.
`MAC_ROLE/UNICAST` remains the historical diagnostic fallback and targets a
peer COMPLETE MAC.

Broadcast reassembly MUST be bounded and keyed by canonical source MAC.
COMPLETE from one source MUST NOT clear a pending START from another. Duplicate
START replaces and counts the old state; orphan CONT, timeout, oversize and
RESERVED are rejected and counted. The physical source is hop-local metadata,
not cryptographic proof of the original Reticulum sender.

### V1 test vectors

| Name                       | Canonical public identity (hex)                                                                                                    | SHA-256 digest                                                     | COMPLETE/logical    | START               | CONTINUATION        |
| -------------------------- | ---------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------ | ------------------- | ------------------- | ------------------- |
| existing hardware identity | `fd48f23ef47e1f185f29f0d186c2d89702dc4dc60f967551393de7cf85560739066e89d8bdd6c0db8d82e0b204e6d9db2671f080d710fa96c30cb4cb0936b33d` | `956bec65f32d74233bf811fb4d2d331484e5817ad6d0375b0262c0d70497b795` | `96:6b:ec:65:f3:2c` | `96:6b:ec:65:f3:2d` | `96:6b:ec:65:f3:2e` |
| sender transport identity  | `07a37cbc142093c8b755dc1b10e86cb426374ad16aa853ed0bdfc0b2b86d1c7ce7f162a10bec559afea195e4dce84b69568d5d2cb0963eb446c0685e2b17f2f0` | `a15fb39cbea79dd8cd7dcc5e779e06eb2881fda9db6816678803238baf09e6b9` | `a2:5f:b3:9c:be:a4` | `a2:5f:b3:9c:be:a5` | `a2:5f:b3:9c:be:a6` |
| independent identity       | `64b101b1d0be5a8704bd078f9895001fc03e8e9f9522f188dd128d9846d48466882d0ea3b2864e7a587f3e698cea4459998312e655e05fa5e8b5119d8baac8cd` | `5822eb6dff0b9828843ace61d6419d49d2b120ab449ec8ef06566faf825404c0` | `5a:22:eb:6d:ff:08` | `5a:22:eb:6d:ff:09` | `5a:22:eb:6d:ff:0a` |

The machine-readable source is `test/vectors/espnow_mac_v1.csv`. The embedded
C++ implementation and the independent Python `hashlib` reference in
`tools/derive_espnow_mac.py` both validate these vectors.

### ESP8266 identity-derived hardware regression

Two D1 minis independently emitted the exact first two vector results. The
receiver's factory STA address `8c:aa:b5:7b:db:35` produced the public-identity
derived COMPLETE address `96:6b:ec:65:f3:2c`; the sender's factory address
`3c:61:05:cf:d1:54` produced `a2:5f:b3:9c:be:a4`. The factory addresses are
logged only as diagnostics and are not hash inputs. The corresponding START and
CONTINUATION aliases matched the committed vector values.

The derived-address role regression completed 1,000 COMPLETE/START/CONT cycles
(3,000 physical sends) with zero wrong source address, length, payload, send
failure or queue drop. A 483-byte genuine encrypted packet then crossed as
250+233 bytes, authenticated/decrypted, and returned its standalone proof to
the sender after it had restored `a2:5f:b3:9c:be:a4`. A synthetic 500-byte body
crossed byte-exactly as 250+250. The full identity-derived endurance result and
raw-log paths are recorded in `REPORT.md` and `RESULTS.csv`.

That final regression completed 1,000/1,000 fragmented genuine Reticulum
transactions and proofs in 760.547 seconds with zero transport failure, reset,
orphan continuation or progressive heap loss. Mean proof latency was 592.952 ms,
mean two-frame transport time was 26.243 ms, minimum sender heap was 31,432
bytes, and every 100-transaction checkpoint reported 32,952 bytes free.

## Decision

**The current ESP8266 result is zero-overhead 250 + 250 source-MAC-role
framing.** The earlier API-only investigation rejected implicit framing because
it had no unambiguous role marker. Subsequent hardware work proved that the
supported `wifi_set_macaddr(STATION_IF, ...)` API can place the role in the
source MAC while ESP-NOW remains initialized. The V1 identity-derived scheme
above replaces the earlier factory-derived/manual aliases.

This is a hop-local physical adaptation, not an end-to-end sender identity or
leaf-node protocol:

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

An interface MUST reassemble before handing a packet upward and MUST frame any
complete outgoing RNS packet identically, whether Reticulum originated it
locally or is forwarding it. A relay uses its own role aliases on its outgoing
hop; it does not preserve the preceding hop's source MAC. The derivation binds
the physical Reticulum node/interface Identity, never an application
Destination. ESP8266 Transport mode is not yet resource- or hardware-tested,
but this framing deliberately places no leaf-only restriction on it.

For platforms where live source-role selection is not proven, the recommended
portable fallback remains **strategy D: a two-byte header on every physical
frame**. It maps up to 496 Reticulum bytes into two transmissions and a 497–500
byte packet into three.

Historical finding: the ESP8266 NONOS ESP-NOW API has no supported,
application-controlled out-of-band frame-role field other than selecting the
interface source address. Reticulum does not encode its total raw packet
length in its header. Receiver state alone can make an ordered two-frame demo,
but cannot make it unambiguous and self-synchronising after frame loss.

Strategy C (header on only the first fragment) is implemented for comparison.
It maps 498 bytes into two frames, but is not recommended because a continuation
received after a lost START has no marker and can be mistaken for a direct raw
Reticulum packet.

## What the APIs expose

The exact ESP8266 Arduino core 3.1.2 / NONOS SDK header declares:

```cpp
typedef void (*esp_now_recv_cb_t)(u8 *mac_addr, u8 *data, u8 len);
typedef void (*esp_now_send_cb_t)(u8 *mac_addr, u8 status);
int esp_now_send(u8 *da, u8 *data, int len);
```

Receive therefore exposes the source MAC, body and body length. Send completion
exposes peer MAC and status. Peer APIs expose role, channel and encryption key,
but those are peer configuration, not per-frame user metadata.

The ESP-NOW action frame contains a MAC header, category/OUI, a stack-generated
anti-relay random value, and a vendor-specific element containing fixed
type/version fields plus the 0–250-byte body. The public ESP8266 API cannot set
the reserved/version/random fields per frame. Its generic manufacturer-IE
callback is not an ESP-NOW transmit extension. Patching proprietary frame
internals or MAC headers was deliberately rejected.

Current ESP32 ESP-IDF receive callbacks expose richer `esp_now_recv_info_t`
metadata (source/destination and radio receive control), but no portable,
sender-controlled START bit. ESP-NOW v2 has a `More Data` element bit for its
own multi-element representation; that is not a user marker available on an
ESP8266 v1 sender. See the [official ESP-NOW frame and API documentation](https://docs.espressif.com/projects/esp-idf/en/latest/esp32/api-reference/network/esp_now.html).

Classification: the negative result and in-band framing are ESP8266/ESP32
portable. Any scheme that rewrites proprietary action-frame fields would be
undocumented/experimental and is **NOT SUITABLE FOR PRODUCTION**.

## Why implicit state is ambiguous

Reticulum's raw header carries flags, hop count, one or two destination fields,
context and data. It carries no total packet length. `Packet::unpack()` receives
the complete raw-buffer length from the interface and treats all remaining bytes
as data.

For an idle receiver, a 250-byte body has two valid interpretations:

1. one complete 250-byte Reticulum packet;
2. bytes 0–249 of a 251–500 byte Reticulum packet.

Waiting briefly for a second body only moves the distinction into time. The
same observation sequence can mean a fragmented packet or two direct packets.
If START is lost, the continuation has no way to identify itself. Sender
serialization and a guard interval reduce collisions but do not restore frame
boundaries after loss or reset. This violates the fail-closed error requirements.

The continuation receive length _would_ determine final length cleanly
(`250 + continuation_length`) once the role was known. The unsolved issue is
role, not length.

## Tested candidate mappings

### A — out-of-band marker

Rejected: no supported marker in the ESP8266 API, and no equivalent portable
application-controlled field on ESP32.

### B — implicit state/timing

Rejected for production: zero payload overhead, but exact-250 packets are
ambiguous and loss destroys synchronisation. A lab demo would require a timeout
and an inter-packet guard, adding latency and remaining unable to reject an
orphan continuation at the transport boundary.

### C — first-header-only (comparison implementation)

Wire representation:

```text
raw length 1..249: raw RNS bytes
raw length 250..500:
  first: [7-bit magic | 9-bit total length] [up to 248 RNS bytes]
  later: [up to 250 RNS bytes]
```

Frames are `248 + 250 = 498` RNS bytes in two transmissions. A 499/500-byte
packet needs a third 1/2-byte continuation. Compliant senders never send a raw
250-byte packet directly, so the START is identifiable. Continuations are not,
which is fatal after lost START, duplicates, or a sender reset.

### D — header on every fragment (recommended)

Every frame starts with this big-endian 16-bit header:

```text
3-bit magic | 9-bit original RNS length | 2-bit index | 2-bit (count - 1)
```

Each frame carries 248 RNS bytes. Frame count is derived from total length and
validated. A packet is emitted only after all exact expected indices and lengths
arrive. The output is byte-for-byte identical to the input.

State is bounded and keyed by source MAC. The host implementation defaults to
four compile-time slots, one incomplete packet per peer. A new index-zero frame
restarts that peer; a nonzero frame while idle is rejected; unexpected index,
duplicate continuation, bad length or timeout clears only that peer. No
incomplete bytes are passed to Reticulum.

An initial 250 ms timeout is reasonable for a hardware prototype versus the
previously measured ~19 ms ESP-NOW send callback, but it is not yet a measured
inter-fragment setting. Hardware must record frame-one arrival to frame-two
arrival and then set a margin from that distribution.

The portable implementation and host tests are in
`src/espnow_framing.h` and `test/host/test_espnow_framing.cpp`.

## Boundary results

| Raw RNS | Strategy C frame sizes | C overhead | Strategy D frame sizes | D overhead |
| ------: | ---------------------- | ---------: | ---------------------- | ---------: |
|       1 | 1                      |          0 | 3                      |          2 |
|      50 | 50                     |          0 | 52                     |          2 |
|     100 | 100                    |          0 | 102                    |          2 |
|     200 | 200                    |          0 | 202                    |          2 |
|     240 | 240                    |          0 | 242                    |          2 |
|     248 | 248                    |          0 | 250                    |          2 |
|     249 | 249                    |          0 | 250 + 3                |          4 |
|     250 | 250 + 2                |          2 | 250 + 4                |          4 |
|     251 | 250 + 3                |          2 | 250 + 5                |          4 |
|     252 | 250 + 4                |          2 | 250 + 6                |          4 |
|     300 | 250 + 52               |          2 | 250 + 54               |          4 |
|     400 | 250 + 152              |          2 | 250 + 154              |          4 |
|     497 | 250 + 249              |          2 | 250 + 250 + 3          |          6 |
|     498 | 250 + 250              |          2 | 250 + 250 + 4          |          6 |
|     499 | 250 + 250 + 1          |          2 | 250 + 250 + 5          |          6 |
|     500 | 250 + 250 + 2          |          2 | 250 + 250 + 6          |          6 |

Host tests cover all rows plus missing START, unexpected/duplicate
continuations, duplicate/new START, timeout, malformed continuation length,
two simultaneous peers, exact maximum reassembly, and 1,000 alternating
small/maximum host transactions. They pass with warnings treated as errors.
Existing ESP8266 Reticulum sender firmware also recompiles.

## Actual Reticulum maximum

`RNS::Type::Reticulum::MTU` is exactly 500 in this microReticulum checkout.
`Packet::pack()` rejects raw packets over that value, and the physical adapter
must therefore statically buffer at most 500 reconstructed bytes. The ordinary
packet constructor limits data to the conservative 464-byte MDU. Header-one
encrypted SINGLE packets have a 383-byte plaintext MDU and do not necessarily
produce a 500-byte raw packet. Header-two/plain/IFAC shapes differ, so transport
framing must nevertheless support the protocol MTU rather than optimise only
the current leaf packet shape. IFAC is physical-interface framing and must be
included in the bytes adapted by a future IFAC-capable interface.

## Radio-efficiency comparison

For a stream divided into full 500-byte RNS packets (decimal firmware sizes):

| Firmware | RNS packets | ideal zero-overhead frames/ACKs | strategy D frames/ACKs | ideal ESP-NOW body bytes | D body bytes |
| -------: | ----------: | ------------------------------: | ---------------------: | -----------------------: | -----------: |
|   500 KB |       1,000 |                           2,000 |                  3,000 |                  500,000 |      506,000 |
|   600 KB |       1,200 |                           2,400 |                  3,600 |                  600,000 |      607,200 |
|   700 KB |       1,400 |                           2,800 |                  4,200 |                  700,000 |      708,400 |

Thus ideal framing would eliminate one action frame and MAC callback per full
packet (33.3% fewer than strategy D). Strategy D adds 1.2% ESP-NOW application
bytes for full packets. These are transport counts, not an OTA design or energy
estimate; Reticulum Resource and firmware-update overhead are excluded.

## Hardware status and next test

No serial devices were present while this focused experiment ran, so no new RF
or genuine 500-byte Reticulum/proof claim is made. Existing encrypted/proof
functionality remains a regression requirement and its firmware rebuild passed.

The next hardware artifact should integrate strategy D behind a
`physical_mtu()` adapter and use a fixed callback-to-loop ring of at least three
250-byte frames. It must serialize sends via callbacks, measure inter-frame
arrival, queue high-water, reassembly and crypto/proof latency, then run 1,000
large proven transactions plus alternating small/large traffic. Strategy C may
be flashed only as a comparison and must remain marked experimental.

## Explicit answers

1. **Can a maximum standard packet use exactly two v1 transmissions? No, not
   safely with the supported APIs.** A 500-byte packet needs three frames in the
   recommended format.
2. **START versus CONTINUATION:** strategy D uses the two-byte in-band header's
   index/count fields. No supported out-of-band marker was found.
3. **Payload consumed:** two bytes of every ESP-NOW application body.
4. **Final length:** the nine-bit original-length field, validated against
   fragment count, index and exact physical-frame length.
5. **Exactly 250 bytes:** unambiguous in strategy D; it is encoded as frames of
   250 and 4 bytes. It is ambiguous in a zero-overhead implicit scheme.
6. **Genuine encryption/proofs:** already proven for direct small frames, but
   not yet hardware-proven through this new reassembler.
7. **Loss robustness:** host tests reject either missing half, late/duplicate
   continuation and timeout without emitting incomplete bytes. RF tests remain.
8. **ESP8266/ESP32 portability:** yes for strategy D because it uses only the
   documented application body, source MAC and receive length.
9. **Undocumented behavior:** none in strategy D. The rejected out-of-band
   ideas would require it.
10. **Overhead:** six transport bytes and three action frames for a full
    500-byte packet, versus zero bytes/two frames for the unattainable ideal.
    The first-header-only experiment uses two bytes but still needs three frames
    at 499–500 bytes.
11. **Public format:** strategy D until a supported portable out-of-band role
    bit exists. Expose `physical_mtu()` so ESP-NOW v2 can bypass fragmentation.

## Subsequent hardware experiment: source-MAC roles

Two physical D1 minis were used to test a zero-payload-overhead alternative.
ESP8266 NONOS exposes the supported `wifi_set_macaddr(STATION_IF, mac)` API;
`esp_now_send()` has no per-send interface/source selector. Changing the live
STA MAC after ESP-NOW initialization did not clear the configured destination
peer and did not require reinitialization.

Three locally administered unicast aliases encode role in the low two bits of
the final octet (`00 COMPLETE`, `01 START`, `10 CONT`). The logical address is
recovered by clearing those bits. The first octet is made local/unicast and bit
2 is toggled. That extra toggle is essential on ESP8266: the first attempted
COMPLETE alias collided with the SDK-derived SoftAP MAC and
`wifi_set_macaddr()` rejected it, while START/CONT worked. The corrected sender
aliases were `3a:61:05:cf:d1:54/55/56`; the receiver's stable COMPLETE address
was `8a:aa:b5:7b:db:34`.

The corrected hardware stress run completed **3,000/3,000 positive MAC sends**:
1,000 each COMPLETE, START and CONT, with no ESP-NOW reinitialization or peer
updates. Receiver checkpoints reached 6,000 cumulative valid frames across two
runs with zero wrong source MAC, payload, continuation length or queue drop.
All continuation lengths 1, 2, 10, 50, 100, 187, 249 and 250 were preserved.
MAC switching was 18–359 us, mean 221.6 us; send callbacks were 0.410–9.491 ms,
mean 2.804 ms. The first failed mapping is retained in the logs as a useful
namespace constraint.

A genuine encrypted SINGLE packet then exercised the complete adapter. A
383-byte plaintext produced a 483-byte raw Reticulum packet, transported as
250 + 233 bytes with no adaptation bytes. The receiver reconstructed it,
authenticated/decrypted all 383 expected bytes and generated a standalone
83-byte proof; the sender validated it. Final-run timings were 25.408 ms between
fragment arrivals, 43.125 ms sender transport completion and 609.136 ms
send-to-proof. Sender minimum sampled heap was 32,736 bytes; receiver dispatch
sampled 33,672 bytes free with a 31,744-byte largest block.

A separate synthetic maximum-MTU pattern proved exact physical capacity:
**500 bytes -> 250 + 250 -> byte-identical 500 bytes**, zero adaptation bytes,
two positive MAC callbacks, 29.217 ms sender transport time and 10.350 ms
between receiver fragment arrivals. This synthetic pattern was deliberately not
passed to Reticulum as though it were a valid packet.

The sender restores COMPLETE immediately after its last fragment, before a
proof can arrive. The successfully received proof demonstrates that receive
addressing survives role changes under this serialized design. Lost START makes
CONT an identifiable orphan and it is dropped; lost CONT leaves state until the
100 ms prototype timeout. COMPLETE clears a partial; a new START replaces it.

### Production decision

The requested fragmented endurance run was repeated with a 1,200-second serial
capture ceiling and completed normally after 760.345 seconds. It delivered
**1,000/1,000 genuine 483-byte encrypted Reticulum packets and 1,000 standalone
proofs with zero failures**. This comprised exactly 1,000 START frames, 1,000
CONT frames and 2,000 positive data-frame MAC callbacks. Mean two-frame transport
time was 26.477 ms; proof latency was 576.440--638.358 ms with a 592.630 ms mean.
Minimum sender heap was 32,216 bytes, final heap was 34,568 bytes, and the final
largest block was 32,992 bytes. No reset, watchdog event, negative MAC callback,
or orphan continuation appeared in the logs. Together with the earlier physical
role stress, this satisfies the ESP8266 endurance requirement. ESP-NOW peer
encryption was not tested; Reticulum end-to-end encryption was.

ESP32 has `esp_wifi_set_mac()` and an ESP-NOW peer `ifidx`, but equivalent live
per-frame MAC mutation has not been hardware-tested and should not be assumed.
Thus classification is **ESP8266 hardware-proven; ESP32 needs a
different/API-specific test**. The 2-byte self-describing header remains the
portable fallback until hardware error injection, symmetric large sends, ESP32
behavior and SDK-version stability are complete.

## Broadcast reliability and Reticulum retry

MAC_ROLE broadcast is a best-effort opaque-packet carrier. A positive local
ESP-NOW send callback only advances START/CONT sequencing and releases local TX
state; it is not remote delivery confirmation and creates no acknowledgement
frame. Normal transmission uses one COMPLETE frame, or one START plus one CONT
frame. The interface never repeats those frames on its own.

Delivery policy belongs to the Reticulum owner above the interface. Standalone
proven packets wait three seconds for a proof. A missing proof schedules a
bounded retry after 100 ms plus deterministic 0--40 ms transaction-derived
jitter. The final tested policy permits seven total attempts. Every retry reuses the
already-packed raw packet, so encrypted bytes, packet hash, raw length and raw
SHA-256 remain identical. This differs deliberately from microReticulum's
reference-compatible `Packet::resend()`, which repacks an encrypted packet and
therefore changes its ciphertext and packet hash.

The pinned microReticulum duplicate filter originally discarded a duplicate
before local destination dispatch and proof generation. That made a naive
byte-identical retry unable to recover a lost proof. The isolated
`microReticulum-proof-retry.patch` adds `Packet::receipt_resend()` and a bounded
cache of packets that were authenticated, delivered to a local destination and
proven. A matching retry is checked against that cache before the shorter
general packet-hash history: application dispatch is suppressed, while the
appropriate local destination regenerates the proof. A non-target node has no
matching authenticated-local cache entry and therefore neither dispatches nor
proves.

The three-attempt experimental starting point was rejected by hardware: one
controller packet and one leaf response exhausted it during a superseded
1,000-run. Five attempts then completed 1,000 controller requests plus 1,000
leaf responses with 2,140 DATA attempts, zero final failures and zero duplicate
application dispatch. That 1,000-run used a five-attempt bound; attempt
distribution over those 2,000 proven DATA
packets was 1,874 / 113 / 12 / 1 / 0 for attempts one through five. The sole
attempt-four recovery was a 483-byte controller-to-B packet and remained
byte-identical. A subsequent 10,000-run qualification attempt needed attempt
five by transaction 718, so the production experiment increased the bound to
seven rather than running with no tail margin. These are Reticulum retries;
there are still no receiver-
generated ESP-NOW acknowledgements and no unconditional physical duplication.

The final hardware qualification completed 20,000 logical DATA deliveries
(10,000 controller requests plus 10,000 leaf responses) in 21,256 DATA
attempts. Attempt success counts were 18,897 / 972 / 110 / 20 / 1 / 0 / 0,
with zero retry exhaustion and zero duplicate application dispatch. An
independent `(origin, sequence)` scan also found 20,000 unique dispatches and
no duplicate key. A controlled follow-up dropped all seven attempts of one
transaction, observed exactly one bounded failure, and then completed the next
19 controller transactions. Thus seven is the tested finite policy bound, not
a framing property or a claim of guaranteed delivery on every RF path.

For the tested ESP32/ESP8266 hardware, MAC_ROLE broadcast plus Reticulum
proof-driven retry is the preferred ESP-NOW v1 physical mode. MAC_ROLE unicast
is retained as a diagnostic and fallback. The preference depends on the
Reticulum owner preserving exactly packed bytes, bounded retry, authenticated
duplicate suppression and proof replay; a plain application that uses only
local ESP-NOW callback success does not inherit this reliability result.
