# ESPHome Reticulum Native API gateway

This service exposes one plaintext, ordinary ESPHome Native API TCP endpoint
for each configured Reticulum node. It converts only framing and lifecycle:

```text
TCP:    00 | varint body length | varint message type | protobuf body
Buffer: u16-le body length      | u16-le message type | protobuf body
```

The protobuf body is never decoded by the gateway. ESPHome's embedded
`APIConnection` continues to own discovery, entity keys, state subscriptions,
commands, services, batching, and deduplication.

Copy `config/gateway.example.yaml`, replace the modem path, state directory,
and node public identities, then run:

```sh
python -m esphome_reticulum_gateway.main /path/to/gateway.yaml
```

Each `listen_port` is added to Home Assistant with its stock ESPHome
integration using the gateway host and configured port. Only one TCP client is
accepted per virtual node; a second client is closed explicitly. Buffers and
write stalls are bounded, and a failed Reticulum Link closes the corresponding
TCP connection so the normal client reconnect policy can run.

The LAN endpoint is plaintext. Use it only on a trusted LAN or behind an
appropriate private network boundary. Reticulum Link encryption protects the
radio side end to end; the ESP32 modem receives only opaque RNS packets and the
gateway's public identity. Native API Noise termination and mDNS advertisement
are not implemented in this milestone.

For an attached modem recovery test or an operational modem reset, send
`SIGUSR1` to the gateway process. The gateway pulses reset through the serial
connection it already owns and waits for modem reconfiguration; opening a
second serial reader is unsupported because it can consume the modem's boot
handshake. TCP sessions whose Reticulum Links fail are closed and left to the
stock ESPHome client's reconnect policy.

Docker Compose uses host networking so the configured TCP listeners are
directly exposed. It passes only `${MODEM_DEVICE}` and persists the Reticulum
identity below `/var/lib/esphome-reticulum`; it does not require privileged
mode.
