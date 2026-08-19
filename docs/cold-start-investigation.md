# Cold simultaneous-Link startup investigation

Investigation date: 2026-08-15. This is a diagnostic finding, not a production
change recommendation. No startup sleep, timeout increase, or serialized
scheduler was installed.

## Outcome

The reported failure is reproducible, but simultaneous API startup is not the
primary cause. Fresh zero-separation Hello trials passed 48/50 for both nodes:
node A passed 48/50 and node B passed 50/50. Node A alone passed only 8/10,
while node B alone passed 10/10. Both fresh failures stopped before the Linux
Link became ACTIVE, so the observed asymmetry exists without concurrency.

The direct failure is loss of one-shot Reticulum Link-establishment traffic on
the broadcast ESP-NOW medium. A second, high-confidence microReticulum lifecycle
defect amplifies an ordinary lost handshake into progressive heap exhaustion:

1. An incoming Link waits in `HANDSHAKE` for the initiator's one-shot `LRRTT`.
2. microReticulum's `Link::__watchdog_job()` is an unported block inside a
   `/*p TODO ... */` comment, so a responder that misses `LRRTT` never applies
   its configured establishment timeout and is retained indefinitely.
3. A closed `LinkData` also caches a `Channel` whose object owns a copy of that
   Link. `link_closed()` shuts the Channel down but does not clear it, leaving a
   `LinkData -> Channel::Object -> LinkData` shared-pointer cycle.

This explains why a fresh attempt usually works, why a reconnect is sufficient,
and why repeated gateway-cold/node-warm attempts become rapidly worse and end
in an ESP8266 reboot. Confidence is **high** for the lifecycle defects and
**medium-high** that directional loss of the one-shot Link handshake is the
first-attempt trigger.

## Primary matrix

The primary matrix contains 191 completed trials. Experimental and interrupted
runs are retained separately and are not included in that total.

| Configuration                                                  | Trials | A success | B success |                                             Both success | Interpretation                                 |
| -------------------------------------------------------------- | -----: | --------: | --------: | -------------------------------------------------------: | ---------------------------------------------- |
| A only; gateway cold, modem warm, A freshly rebooted           |     10 |      8/10 |         — |                                                     8/10 | Directional failure exists without concurrency |
| B only; gateway cold, modem warm, B freshly rebooted           |     10 |         — |     10/10 |                                           Node asymmetry |
| A+B full API; gateway cold, modem warm, nodes freshly rebooted |     10 |      9/10 |     10/10 |             The only failure stopped at Hello/Link setup |
| A+B Hello, zero separation; nodes freshly rebooted             |     50 |     48/50 |     50/50 |        48/50 both; both failures were pre-ACTIVE A Links |
| A+B bare Link/Channel/Buffer open; nodes freshly rebooted      |     10 |     10/10 |     10/10 |                                        No API bytes sent |
| A+B raw Buffer echo, no ESPHome; nodes freshly rebooted        |     10 |     10/10 |     10/10 |                             Exact bidirectional payloads |
| Gateway cold, modem cold, nodes freshly rebooted               |     10 |     10/10 |     10/10 |                 Modem reset is not intrinsically harmful |
| Gateway cold, modem warm, nodes warm                           |     20 |      9/20 |      1/20 |                      Persistent Link state exhausts heap |
| Gateway cold, modem cold, nodes warm                           |     10 |      3/10 |      5/10 | Same node-warm degradation; modem reset does not cure it |
| Non-zero stagger, both orders, freshly rebooted nodes          |     50 |     50/50 |     50/50 | Diagnostic improvement, but only two zero-delay failures |

The 50 non-zero-stagger passes versus 48/50 zero-delay passes are not evidence
of a sharp concurrency threshold. With only two failures, the chance that both
land in one of two equal-sized groups under the null is about 0.247. Reversing
startup order did not expose a consistent “second node loses” rule.

An additional warm-gateway experiment kept one gateway process running and
opened simultaneous clients repeatedly. Even with an experimental Channel
cycle-break, both nodes passed only 4/20 before heap depletion and reboot. A
single-node cleanup trace passed 6/8. Those runs are experimental evidence, not
baseline rates, but they reject gateway process startup as the retaining owner.

## Cross-layer timeline

Successful fresh simultaneous sessions had these elapsed distributions
(`min / median / max`, milliseconds):

| Event                                       |                   Node A |                   Node B |
| ------------------------------------------- | -----------------------: | -----------------------: |
| Linux Link ACTIVE and Buffer open           |    588.3 / 787.6 / 989.4 |    588.0 / 589.7 / 988.6 |
| HelloResponse reaches TCP client            | 1189.6 / 1789.7 / 6191.4 | 1189.9 / 1390.7 / 4591.3 |
| Initial states complete (full-start trials) | 3031.2 / 3033.3 / 6634.0 | 3031.5 / 3432.4 / 6634.9 |

All full-start failures occurred before Hello completed. Once Hello succeeded,
no ListEntities or initial-state failure was observed. Consequently discovery,
subscription, and the initial-state burst are not the trigger.

Two distinct failure timelines were captured:

### `LINK_ESTABLISHMENT_LOSS`

TCP was accepted, a Link request was created, the node observed physical Link
traffic, but Linux never reached Link ACTIVE. Both failures in the 50-trial
fresh zero-delay set are in this class. Node A's negative ESP-NOW callback on
some Link responses supplies direct RF-direction evidence; a positive callback
is not treated as remote delivery.

### `RESPONDER_ACTIVATION_STALL`

Linux reached Link ACTIVE, opened Buffer, accepted Hello, and emitted the first
Channel record. The ESP8266 did not fire its local `link_established` callback,
so it had no Channel, Buffer, or APIConnection. It remained in `HANDSHAKE`
waiting for `LRRTT`. Six of the 30 failed sessions in the 20-trial
gateway-cold/modem-warm/nodes-warm run were post-ACTIVE stalls; the other 24
failed before ACTIVE after heap had already deteriorated.

Extending the diagnostic client wait to 12 seconds and the stock client path to
30 seconds did not make stalled sessions complete. They recovered only after a
new Link/client attempt. This is lost state, not merely a tight deadline.

## Resource evidence

Fresh diagnostic API nodes had roughly 12.3 KiB free heap before Link startup
and commonly 10–12 KiB at the first Link/Buffer open. During repeated warm-node
replacement, each retained generation cost roughly 2.6–3.4 KiB; observed opens
fell through 7.9, 5.3 and 2.7 KiB before generation reset on reboot. The largest
free block and free heap fell together, so this is retained allocation pressure,
not fragmentation alone.

The APIConnection count was one at every successful replacement. Cleanup traces
showed the old ESPHome connection was removed before the next was installed,
rejecting `APIServer` client accumulation. The no-ESPHome Buffer firmware had
about 27.0 KiB at boot, about 21.4 KiB with Link/Channel/Buffer open, and passed
10/10 exact two-node echoes.

The ESP8266 RNS loop itself stayed below approximately 1 ms in successful
startup traces. Whole component iterations reached roughly 250–900 ms because
the current physical send path waits synchronously for radio completion. This
is measurable latency, but successful Links and Hello responses remained far
inside client timeouts and failures made no continued progress.

The ESP32 modem reported zero RX queue drops, TX queue overflows/callback
failures, orphan continuations, reassembly aborts, oversized assemblies, or
reassembly timeouts in the correlated primary runs. Its free heap remained
about 255 KiB. Linux used per-session threads rather than an async event loop;
TCP acceptance, Link callbacks, Buffer writes and TCP forwarding were prompt,
with no scheduling stall correlated to failure.

## Timeout audit

| Timeout                                | Definition / start                                                         | Satisfied by                   | Finding                                                           |
| -------------------------------------- | -------------------------------------------------------------------------- | ------------------------------ | ----------------------------------------------------------------- |
| aioesphomeapi handshake                | `HANDSHAKE_TIMEOUT = 30.0` in `aioesphomeapi.connection`; connection start | completed Native API handshake | Stock value; not causal                                           |
| Gateway Link                           | `GatewayNodeConfig.link_timeout`, default 45 s; after `RNS.Link` creation  | established callback           | Bounds a lost Link; increasing it cannot restore a lost handshake |
| microReticulum initiator establishment | first-hop timeout plus 6 s/hop                                             | valid LRPROOF                  | Initiator timeout exists                                          |
| microReticulum responder establishment | 6 s/hop + 360 s keepalive                                                  | valid LRRTT                    | Configured but never executed because watchdog is unported        |
| Gateway Buffer write stall             | 30 s, reset after every accepted byte                                      | complete record admission      | No observed admission timeout                                     |
| Diagnostic phase wait                  | normally 12–15 s                                                           | requested phase response       | Intentionally shorter evidence timer                              |
| ESPHome embedded handshake             | 30 s from APIConnection start                                              | authenticated Hello            | Failed nodes often never created APIConnection                    |

## Fix-layer decision

Ranked future fix locations:

1. **microReticulum Link lifecycle — primary.** Port a cooperative Link watchdog
   and call it from `Transport::jobs()` for incoming `HANDSHAKE` and active Links;
   deterministically release the cached Channel during `link_closed()`. Add a
   regression that drops LRRTT and proves timeout cleanup and stable live-object/
   heap counts across replacements.
2. **microReticulum/reference Link establishment robustness — secondary.** Add a
   protocol-compatible recovery for a lost LRRTT or LRPROOF, such as bounded Link
   establishment retransmission, or allow a cryptographically valid first Link
   packet to complete responder activation. This needs interoperability review;
   it should not be slipped in as an application delay.
3. **ESP-NOW physical/interface reliability — deployment-specific.** Broadcast
   has no end-to-end receiver acknowledgement. Link-level bounded recovery is
   preferable to changing the qualified framing or MAC-role scheme.

Rejected locations:

- **Gateway startup scheduler:** single A fails independently, the stagger result
  is not statistically sharp, and serialization does not release retained
  embedded Links.
- **Home Assistant/aioesphomeapi:** it correctly times out a session that makes no
  progress; a longer timeout leaves the same lost state.
- **ESPHome API carrier / initial-state iterator:** failures precede embedded
  APIConnection creation, while raw Buffer and all post-Hello stages pass.
- **Channel or Buffer wire semantics:** 10/10 cold two-node echo trials and the
  earlier 10,000-operation qualification pass; no framing/window change is
  justified.
- **ESP32 modem queues or Linux scheduling:** correlated counters and timing are
  clean.

## Exact next implementation task

Create a focused microReticulum change that (1) ports the Link watchdog into the
cooperative Transport loop, (2) breaks the Link/Channel ownership cycle on close,
and (3) adds a dropped-LRRTT lifecycle regression. Review the interoperable
activation/retransmission behavior separately before changing the Link wire
procedure. Then rerun the fresh 50-trial zero-delay and the 20-trial node-warm
replacement matrices. Do not add a gateway sleep or inflate client timeouts.
