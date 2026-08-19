# ESPHome 2026.7.4 Native API transport-reuse investigation

This investigation and follow-up proof use the pinned ESPHome 2026.7.4 source.
They do not implement Reticulum or entity adapters. Their purpose is to identify
and prove the smallest seam that preserves ESPHome's existing API behavior while
replacing TCP/Noise with a packet-oriented carrier.

## Architecture map

| Concern                        | ESPHome 2026.7.4 implementation                                                                                                        | Coupling                                                                                                                       |
| ------------------------------ | -------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------ |
| Message definitions and codecs | `components/api/api_pb2.h/.cpp`, using `ProtoMessage`, `ProtoWriteBuffer`, and `APIBuffer` from `proto.h/.cpp` and `api_buffer.h/.cpp` | Transport-independent                                                                                                          |
| Incoming message-type dispatch | generated `APIConnection::read_message_()` in `api_pb2_service.cpp`                                                                    | Statically bound to `APIConnection`; not a reusable service object                                                             |
| API semantics                  | `APIConnection` in `api_connection.h/.cpp`                                                                                             | Entity semantics, session state, batching, and transport lifecycle are mixed in one final class                                |
| Discovery                      | `ListEntitiesIterator` plus `APIConnection::try_send_*_info()`                                                                         | Iterator explicitly stores `APIConnection *`                                                                                   |
| Initial states                 | `InitialStateIterator` plus `APIConnection::send_*_state()`                                                                            | Iterator explicitly stores `APIConnection *`                                                                                   |
| Live state publication         | `APIServer`, registered as an ESPHome `Controller`, broadcasts updates to subscribed `APIConnection`s                                  | Requires the server's client collection                                                                                        |
| Command dispatch               | `APIConnection::on_*_command_request()`                                                                                                | Transport-independent entity lookup/call behavior inside `APIConnection`                                                       |
| Entity keys                    | `EntityBase::get_object_id_hash()`, filled by `APIConnection::fill_and_encode_entity_*()`                                              | Transport-independent                                                                                                          |
| Per-client subscriptions       | flags and related state in `APIConnection`; Home Assistant state-subscription definitions are owned by `APIServer`                     | API semantic/session state                                                                                                     |
| Write batching                 | `APIConnection::DeferredBatch`, `process_batch_()`, `dispatch_message_()`                                                              | Semantics are reusable, but maximum batch is hard-coded to TCP's 1,390-byte target and output is delegated to the frame helper |
| Plain framing                  | `APIPlaintextFrameHelper`                                                                                                              | Compact message framing, but implemented as incremental socket-stream parsing                                                  |
| Noise                          | `APINoiseFrameHelper`, `APINoiseContext`, noise-c                                                                                      | Socket stream and Noise handshake/cipher state                                                                                 |
| TCP listen/client ownership    | `APIServer::setup()`, `accept_new_connections_()`, and `remove_client_()`                                                              | Concrete `socket::ListenSocket` and `socket::Socket`                                                                           |
| Socket read/write              | `APIFrameHelper` and its plaintext/Noise subclasses                                                                                    | Base class owns a concrete socket and implements nonvirtual socket operations                                                  |

`api_pb2_service.h` contains a generated `APIServerConnectionBase`, but its
handler methods are empty and nonvirtual. It is not the older, reusable
`ProtoService` abstraction suggested by its filename. The generated decoder is
compiled specifically as `APIConnection::read_message_()` so that the final
class can be devirtualized.

## APIConnection trace

`APIConnection` is `final` and derives from `APIServerConnectionBase`. Its
constructor takes `std::unique_ptr<socket::Socket>` and `APIServer *`, then
constructs either a plaintext or Noise helper at compile time. It owns the
helper, iterator union, client API version, authentication/connection flags,
subscription flags, keepalive timers, deferred entity batch, and optional
feature state.

The useful transport-independent behavior inside it includes:

- generated protobuf decode and request dispatch;
- entity info/state construction and object-key semantics;
- all normal entity command handlers;
- list-entities and initial-state iterator lifecycle;
- state, log, service, and Home Assistant subscription flags;
- device-info, Hello, ping, and disconnect responses;
- deferred state deduplication, batching, and message encoding.

It does not call socket read/write directly after construction. Runtime I/O goes
through `helper_`. That is encouraging, but the current helper boundary is not
replaceable without a core patch:

- the constructor always selects a built-in helper and accepts a socket, not an
  injected helper/transport;
- `APIConnection` is final and the relevant methods are not virtual;
- `APIFrameHelper::is_socket_ready()`, `close()`, `shutdown()`, peer-name
  access, and TCP_NODELAY handling are nonvirtual and dereference `socket_`;
- `APIConnection::loop()` contains socket-read readiness assumptions,
  handshake timeout, TCP-oriented error wording, and keepalive policy;
- buffer preparation and batching query framing padding/footer and assume a
  fixed 1,390-byte TCP batch target;
- `APIServer` owns the shared write buffer and client collection used by live
  state publication, while also owning the TCP listening socket.

Persistent session semantics are not inherently incompatible with Reticulum.
A Reticulum peer session can retain Hello/version, subscription, iterator, and
deduplication state. TCP readiness, partial reads/writes, Nagle control, socket
shutdown, IP peer names, and network-down disconnection are carrier-specific.

## Frame helper and socket findings

`APIFrameHelper` already exposes message-shaped operations:

- `read_packet()` returns message type plus one protobuf body;
- `write_protobuf_packet()` sends one encoded message;
- `write_protobuf_messages()` sends a batch described by `MessageInfo` entries.

This is close to the desired seam. Unfortunately, its base implementation also
owns a socket, overflow stream buffer, receive buffer, Nagle counter, and common
socket error handling. A new helper can use the default constructor, but it
cannot override the nonvirtual readiness/close/peer/Nagle operations, and
`APIConnection` cannot be given that helper.

ESPHome's `socket::Socket` is a compile-time type alias to a concrete platform
implementation (`LWIPRawImpl` on this ESP8266 build), not an abstract interface.
It is therefore not externally subclassable. A Reticulum-backed socket would
require changing the socket architecture or emulating an lwIP TCP endpoint. The
plaintext helper also deliberately performs partial stream reads and writes,
while Noise adds a stream handshake and cipher state. A fake socket would retain
Native API stream framing, buffering, readiness, partial-write behavior,
keepalive, and potentially Noise even though Reticulum delivers complete
authenticated messages. This maximizes unchanged code but is the least clean
carrier adaptation.

## Entity paths

Outbound sensor state follows:

```text
Sensor publishes
  -> ControllerRegistry / APIServer::on_sensor_update()
  -> subscribed APIConnection::send_sensor_state()
  -> send_message_smart_() / DeferredBatch
  -> try_send_sensor_state()
  -> SensorStateResponse + object-id hash
  -> frame helper
```

Binary sensor and switch state use the same generated pattern. Inbound switch
control follows:

```text
message type + protobuf bytes
  -> APIConnection::read_message_()
  -> SwitchCommandRequest::decode()
  -> APIConnection::on_switch_command_request()
  -> App.get_switch_by_key(msg.key)
  -> Switch::turn_on()/turn_off()
```

Retaining `APIConnection` and the `APIServer` controller/client hub therefore
retains discovery, initial states, live state publication, keys, subscriptions,
command behavior, generated dispatch, and services. Reusing only protobuf
classes does not.

Both iterators are final and store `APIConnection *`. They are reusable
unchanged if `APIConnection` is retained. Generalizing them to a message sink is
small mechanically, but the sink would still need nearly all of
`APIConnection`'s entity encoders and batching, so it is not the best first cut.

## Sessions and security

Per-connection state was classified as follows:

| State                                                                  | Classification for Reticulum                                                                           |
| ---------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------ |
| Hello, API version, authenticated/setup state                          | API semantic state to retain; authentication completion becomes trust in the authorized Reticulum peer |
| Entity/list/initial-state iterator and state subscription              | Retain                                                                                                 |
| Service and Home Assistant state/action subscriptions                  | Retain when those features are enabled                                                                 |
| Deferred entity batch and deduplication                                | Retain, with transport-provided maximum payload                                                        |
| Ping/keepalive and disconnect                                          | Policy seam; useful for an always-on bridge but not necessarily for sleepy nodes                       |
| TCP readiness, partial I/O, Nagle, overflow stream bytes, IP peer name | Remove from generic connection semantics                                                               |
| Logs, camera, Bluetooth proxy, voice assistant, Z-Wave, serial proxy   | Optional/out of current scope and compiled out by feature flags                                        |

ESPHome 2026.7.4 removed password authentication. After Hello, plaintext API
auto-authenticates. Noise is isolated in `APINoiseFrameHelper` and is not needed
for protobuf dispatch or entity semantics. For this carrier, an authorized,
encrypted Reticulum destination is the security boundary. Native API Noise
SHOULD NOT be layered over it by default; the unencrypted API message codec must
never be exposed outside the authenticated Reticulum packet.

## Batching

Native API already deduplicates pending entity states and batches up to 34
messages. Its frame helpers concatenate individually framed messages into one
socket write. This logic is valuable and should be retained. The hard-coded
`MAX_BATCH_PACKET_SIZE = 1390` must become a transport capability.

A Reticulum transport can keep the existing compact plaintext message record
(`indicator`, protobuf length varint, message-type varint, protobuf bytes) as an
internal batch envelope, place several records in one Reticulum payload, and
parse all records from that one packet. This preserves message boundaries and
does not require a cross-packet byte stream. Alternatively, a generic transport
API can take the existing `MessageInfo` span directly. No new entity semantics
or custom batching policy is required.

## Controlled ESP8266 compile probes

All probes use ESPHome 2026.7.4, Arduino core 3.1.2, D1 mini, logger, uptime
sensor, GPIO binary sensor, GPIO switch, `network:`, and disabled mDNS. They do
not include Wi-Fi. The control omits `api:`; the other configurations differ
only by plaintext API or API with a fixed Noise key.

| Build                |     Flash |              ELF text | Static RAM |               ELF BSS |                    Delta from control |
| -------------------- | --------: | --------------------: | ---------: | --------------------: | ------------------------------------: |
| Control              | 268,115 B |             266,627 B |   28,788 B |              26,288 B |                                     - |
| Plaintext Native API | 289,707 B |             288,219 B |   28,912 B |              26,368 B |    +21,592 B flash, +124 B static RAM |
| Noise Native API     | 373,223 B | not separately needed |   30,316 B | not separately needed | +105,108 B flash, +1,528 B static RAM |

The plaintext build's API object files total about 18.5 KB of pre-link `.text`;
the remaining delta includes retained raw-lwIP socket support and glue. These
are compile/link measurements only. No Native API client was connected, so
per-connection heap (connection/helper objects, receive/shared/deferred buffers,
and TCP PCB) is not measured.

The result is important: retaining the semantic implementation is not itself a
200 KB penalty for the tested feature set. Noise is the large avoidable cost.
The existing ESPHome + Reticulum feasibility image was 606,345 B flash and
34,712 B static RAM, so a message-transport integration should remain plausible
on the 4 MB target, subject to a real combined build and runtime measurement.

## Candidate comparison

| Approach                                                          | Semantic reuse      | Core patch                                                                            | Stream emulation                                 | Flash outlook                                                               | Complexity                       | External component only  | Upstreamability                | Recommendation          |
| ----------------------------------------------------------------- | ------------------- | ------------------------------------------------------------------------------------- | ------------------------------------------------ | --------------------------------------------------------------------------- | -------------------------------- | ------------------------ | ------------------------------ | ----------------------- |
| A. Injected generic message/frame transport under `APIConnection` | Excellent           | Small, required                                                                       | No                                               | Good; retain roughly the measured plaintext semantic subset, omit Noise/TCP | Moderate                         | No until core seam lands | Excellent if transport-neutral | **Recommended**         |
| B. Existing `APIFrameHelper` unchanged                            | Excellent in theory | Still required because helper cannot be injected and socket operations are nonvirtual | No in a new helper, but current base assumes one | Good                                                                        | Moderate                         | No                       | Good after becoming A          | Insufficient as shipped |
| C. Generated service/ProtoService seam                            | Poor-to-moderate    | Generator/core patch required for reusable dispatch                                   | No                                               | Good                                                                        | High semantic duplication        | No useful seam today     | Moderate                       | Reject as primary seam  |
| D. Reticulum-backed socket adapter                                | Excellent           | Socket-core patch or invasive lwIP emulation                                          | **Yes**                                          | Poor-to-moderate; retains stream/socket framing, and Noise if configured    | High                             | No clean implementation  | Poor                           | Reject                  |
| E. `api_pb2` plus custom entity integration                       | Protobuf only       | None, subject to source-selection mechanics                                           | No                                               | Potentially best                                                            | High and permanently duplicative | Yes                      | N/A                            | Fallback only           |

### Semantic duplication matrix

| Behavior                   | A / generalized helper  | B unchanged                | C service base                                  | D socket adapter                    | E protobuf only         |
| -------------------------- | ----------------------- | -------------------------- | ----------------------------------------------- | ----------------------------------- | ----------------------- |
| ListEntities               | Reuse                   | Cannot instantiate cleanly | Reimplement                                     | Reuse                               | Reimplement             |
| InitialState               | Reuse                   | Cannot instantiate cleanly | Reimplement                                     | Reuse                               | Reimplement             |
| Sensor/binary/switch state | Reuse                   | Cannot instantiate cleanly | Reimplement connection methods                  | Reuse                               | Reimplement             |
| Switch commands            | Reuse                   | Cannot instantiate cleanly | Reimplement handler semantics                   | Reuse                               | Reimplement             |
| Entity keys                | Reuse                   | Cannot instantiate cleanly | Reimplement fillers                             | Reuse                               | Reimplement             |
| Subscription state         | Reuse                   | Cannot instantiate cleanly | Reimplement                                     | Reuse                               | Reimplement             |
| Protobuf dispatch          | Reuse                   | Cannot instantiate cleanly | Generator is currently bound to `APIConnection` | Reuse                               | Reimplement type switch |
| Service dispatch           | Reuse                   | Cannot instantiate cleanly | Partial generated decode only                   | Reuse                               | Reimplement             |
| Existing batching          | Reuse after dynamic MTU | Cannot instantiate cleanly | Reimplement                                     | Reuse unchanged but stream-oriented | Reimplement             |

## Recommended minimum core seam

Preserve `APIConnection` rather than extracting or cloning its semantics. Make
the current helper boundary genuinely carrier-neutral with an additive,
generically useful refactor:

1. Let `APIConnection` accept an injected `std::unique_ptr<APIFrameHelper>` (or
   a narrowly named `APIMessageTransport`) in addition to the existing native
   socket constructor. Keep the class final.
2. Make helper operations carrier-neutral/virtual: message availability,
   receive-one-message, send-one/send-batch, close, peer label, writable state,
   and maximum batch payload. Move TCP_NODELAY and socket overflow behavior into
   the native TCP helpers.
3. Replace the fixed 1,390-byte batch limit with the injected transport's
   maximum encoded payload. Retain `DeferredBatch`, deduplication, and message
   dispatch unchanged.
4. Separate `APIServer`'s semantic controller/client hub from its TCP listener
   just enough to register an externally supplied connection. The least
   disruptive variant is an optional listener plus a public transport-provider
   registration/factory; a cleaner longer-term split is `APIConnectionHub`
   (controller, clients, shared buffer, service/subscription context) with TCP
   and Reticulum providers.
5. Make Python code generation able to enable the API semantic sources without
   unconditionally declaring `network` and `socket` dependencies. Native TCP
   remains the default and API compatibility is unchanged.
6. Permit transport policy to disable TCP keepalive/handshake timeouts where the
   carrier or sleepy-peer lifecycle supplies different liveness semantics.

An additive first patch is expected to touch roughly six existing files
(`api_connection.h/.cpp`, `api_frame_helper.h/.cpp`, `api_server.h/.cpp`) plus
`components/api/__init__.py` and one generic transport header. The conceptual
change is on the order of 100-250 lines, not a rewrite of the 2,500-line
`APIConnection`. Exact diff size should be established by the next compile
prototype.

This abstraction is useful beyond Reticulum: serial, BLE, packet radio,
in-process tests/fakes, and other ordered message carriers can reuse it. ESPHome
core need not contain any Reticulum concept, which makes the change plausibly
upstreamable. Until that seam is upstream, an external component alone cannot
reuse all semantics without either shadowing patched API sources or emulating a
socket; maintaining a small patch series is preferable to implementing a
second ESPHome API.

## Explicit answers

1. The lowest layer with significant reusable semantics is `APIConnection`,
   together with the `APIServer` controller/client hub; generated protobuf alone
   has almost no entity behavior.
2. The highest cleanly transport-independent layer today is the protobuf
   message codec. `APIConnection` is semantically valuable but not cleanly
   transport-independent as shipped.
3. `APIConnection` cannot be reused unchanged: it is final, constructs a
   socket-backed helper, depends on an `APIServer`, and its loop/helper contract
   includes socket readiness, TCP flow control, peer names, and timeouts.
4. Those constructor/helper/server couplings—not entity semantics—prevent reuse.
5. `APIFrameHelper` is almost the right seam, but its current nonvirtual socket
   operations and lack of dependency injection make it insufficient.
6. There is no reusable `ProtoService` in this release. The generated dispatch
   is bound to `APIConnection`; using only the base would duplicate semantics.
7. Both iterators can be reused unchanged if `APIConnection` is retained.
8. Existing sensor, binary-sensor, switch state, and switch command behavior can
   be reused unchanged through `APIConnection`.
9. Existing subscription flags and `APIServer` controller dispatch can be
   reused if the semantic hub retains the injected connection.
10. Existing deduplicating batching can be reused after making its packet limit
    transport-provided.
11. Only the socket-adapter approach forces stream semantics onto Reticulum.
12. Plain API costs +21,592 B flash/+124 B static RAM in the controlled build;
    Noise raises the delta to +105,108 B/+1,528 B. Runtime TCP allocations were
    not measured.
13. Only protobuf-only custom integration requires no core patch, but it
    duplicates the behavior this project intends to preserve.
14. Generalizing and injecting the existing helper, plus registering a
    non-listener connection provider, is the smallest proper core patch.
15. It is plausibly upstreamable as a generic ordered API-message transport.
16. The injected transport approach and socket adapter duplicate the least
    semantics; the former avoids the latter's impedance mismatch.
17. The injected message transport is best for ESP8266 because it can omit
    Noise/TCP while retaining link-time feature pruning and existing batching.
18. `esphome-reticulum` should implement a Reticulum `APIMessageTransport` after
    first prototyping the small generic ESPHome core seam. It should not yet
    implement custom entities around `api_pb2`.

## Generic message-transport proof result

The isolated ESPHome-core proof now injects a fake packet transport into an
otherwise stock `APIConnection` and registers it with the semantic client hub
without opening a listener. The native host runtime ran this sequence:

```text
HelloRequest
ListEntitiesRequest
SubscribeStatesRequest
SwitchCommandRequest
```

It passed Hello, stock sensor/binary/switch discovery, existing initial-state
iteration, sensor and binary-sensor controller publication, normal switch
control and its state response, and existing deferred batching/deduplication.
Entity keys, generated dispatch, iterators, subscriptions, and entity control
remain existing ESPHome code. The harness introduces neither entity adapters
nor a second protobuf dispatch layer.

The fake carrier reports 128-byte maximum-message and maximum-batch capacities;
`APIConnection` now consumes those transport properties instead of TCP's fixed
1,390-byte batch target. It is message-oriented and does not emulate a stream.
The proof also found and covers a valid edge case: an empty protobuf message
with zero carrier framing is still a message and must not be rejected merely
because its encoded byte count is zero.

The exact patch is `patches/esphome-2026.7.4-api-message-transport.patch`. It
changes five ESPHome files (86 insertions, 83 deletions), adding injected-helper
construction, virtual carrier lifecycle/capability methods, dynamic limits, and
optional-listener/injected-connection support. Most changed lines are the
existing listener setup wrapped by one condition; API behavior was not moved.

An identical ESP8266 Native API build measured 289,707 B flash and 28,912 B
static RAM before the patch, and 290,451 B / 28,912 B after it: **+744 B flash,
+0 B static RAM**. The complete fake proof is 294,943 B / 27,744 B; its matching
stock-entity control is 287,659 B / 27,640 B. The latter delta (+7,284 B flash,
+104 B static RAM) includes the complete assertion harness. ESP8266 results are
compile/link measurements because no serial device was present; the host
runtime proof passed.

Before a production carrier, Python source selection should stop pulling the
`network`/socket implementation unconditionally for a packet-only API build.
That is separate from the now-proven semantic seam. Per the review stop, no
Reticulum transport is implemented here.
