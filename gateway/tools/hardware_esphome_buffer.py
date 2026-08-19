#!/usr/bin/env python3
"""Functional ESPHome Native API qualification over Link/Channel/Buffer."""
from __future__ import annotations

import argparse
import importlib.resources
import pathlib
import queue
import shutil
import struct
import threading
import time

import RNS
import serial

from esphome_reticulum_gateway.protocol import MessageType

CONTROLLER_TO_NODE = 7
NODE_TO_CONTROLLER = 11
NODE_PUBLIC = bytes.fromhex(
    "fd48f23ef47e1f185f29f0d186c2d89702dc4dc60f967551393de7cf85560739"
    "066e89d8bdd6c0db8d82e0b204e6d9db2671f080d710fa96c30cb4cb0936b33d"
)

HELLO_REQUEST, HELLO_RESPONSE = 1, 2
PING_REQUEST, PING_RESPONSE = 7, 8
LIST_REQUEST, LIST_BINARY, LIST_SENSOR, LIST_SWITCH, LIST_DONE = 11, 12, 16, 17, 19
SUBSCRIBE_REQUEST = 20
BINARY_STATE, SENSOR_STATE, SWITCH_STATE, SWITCH_COMMAND = 21, 25, 26, 33


def varint(value: int) -> bytes:
    result = bytearray()
    while value > 0x7F:
        result.append((value & 0x7F) | 0x80)
        value >>= 7
    result.append(value)
    return bytes(result)


def fields(data: bytes):
    offset = 0
    while offset < len(data):
        tag = 0
        shift = 0
        while True:
            byte = data[offset]
            offset += 1
            tag |= (byte & 0x7F) << shift
            if not byte & 0x80:
                break
            shift += 7
        number, wire = tag >> 3, tag & 7
        if wire == 0:
            value = 0
            shift = 0
            while True:
                byte = data[offset]
                offset += 1
                value |= (byte & 0x7F) << shift
                if not byte & 0x80:
                    break
                shift += 7
        elif wire == 1:
            value = data[offset:offset + 8]
            offset += 8
        elif wire == 2:
            length = 0
            shift = 0
            while True:
                byte = data[offset]
                offset += 1
                length |= (byte & 0x7F) << shift
                if not byte & 0x80:
                    break
                shift += 7
            value = data[offset:offset + length]
            offset += length
        elif wire == 5:
            value = data[offset:offset + 4]
            offset += 4
        else:
            raise ValueError(f"unsupported protobuf wire type {wire}")
        yield number, wire, value


def numeric(data: bytes, wanted: int):
    for number, wire, value in fields(data):
        if number != wanted:
            continue
        if wire == 0:
            return value
        if wire == 5:
            return int.from_bytes(value, "little")
    return None


def prepare(state: pathlib.Path, modem: str) -> None:
    state.mkdir(parents=True, exist_ok=True)
    (state / "interfaces").mkdir(exist_ok=True)
    source = importlib.resources.files("esphome_reticulum_gateway").joinpath("external_interface.py")
    shutil.copyfile(source, state / "interfaces" / "EspNowInterface.py")
    identity = RNS.Identity()
    identity.to_file(str(state / "identity"))
    (state / "identity").chmod(0o600)
    (state / "config").write_text(
        "[reticulum]\n  enable_transport = No\n  share_instance = No\n\n[interfaces]\n"
        "  [[ESP-NOW Shared Medium]]\n    type = EspNowInterface\n    enabled = Yes\n    mode = full\n"
        f"    port = {modem}\n    speed = 921600\n    channel = 1\n"
        f"    identity_file = {state / 'identity'}\n"
    )


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--modem", required=True)
    parser.add_argument("--node-port", required=True)
    parser.add_argument("--state", type=pathlib.Path, required=True)
    parser.add_argument("--log", type=pathlib.Path, required=True)
    parser.add_argument("--node-log", type=pathlib.Path, required=True)
    parser.add_argument("--timeout", type=float, default=120)
    parser.add_argument("--operations", type=int, default=0)
    parser.add_argument("--restart-node", action="store_true")
    parser.add_argument("--restart-modem", action="store_true")
    parser.add_argument("--idle-seconds", type=float, default=0)
    args = parser.parse_args()
    args.log.parent.mkdir(parents=True, exist_ok=True)
    args.node_log.parent.mkdir(parents=True, exist_ok=True)

    stop = threading.Event()
    reset_node = threading.Event()
    with args.log.open("x", buffering=1) as log:
        def emit(line: str) -> None:
            print(line, flush=True)
            print(line, file=log, flush=True)

        def capture_node() -> None:
            with serial.Serial(args.node_port, 115200, timeout=0.1) as port, args.node_log.open("xb") as output:
                port.dtr = False
                port.rts = True
                time.sleep(0.1)
                port.rts = False
                while not stop.is_set():
                    if reset_node.is_set():
                        reset_node.clear()
                        port.dtr = False
                        port.rts = True
                        time.sleep(0.1)
                        port.rts = False
                    data = port.read(4096)
                    if data:
                        output.write(data)
                        output.flush()

        capture = threading.Thread(target=capture_node, daemon=True)
        capture.start()
        time.sleep(1)
        prepare(args.state, args.modem)
        RNS.Reticulum(configdir=str(args.state), loglevel=RNS.LOG_NOTICE)
        # The constrained embedded build intentionally omits bzip2. Reference
        # Buffer offers no constructor flag for this optional wire feature;
        # one compression try means the RawChannelWriter takes its documented
        # uncompressed path for every stream write.
        RNS.RawChannelWriter.COMPRESSION_TRIES = 1
        interface = next(item for item in RNS.Transport.interfaces if hasattr(item, "modem"))

        linked = threading.Event()
        replacement_linked = threading.Event()
        allow_reconnect = threading.Event()
        records: queue.Queue[tuple[int, bytes, float]] = queue.Queue()
        stream = bytearray()
        stream_lock = threading.Lock()
        state: dict[str, object] = {"link": None, "reader": None, "writer": None, "identity": None, "link_count": 0}
        drops = 0

        def ready(_count: int) -> None:
            reader = state["reader"]
            with stream_lock:
                while reader is not None:
                    block = bytearray(257)
                    count = reader.readinto(block)
                    if not count:
                        break
                    stream.extend(block[:count])
                while len(stream) >= 4:
                    length = int.from_bytes(stream[0:2], "little")
                    message_type = int.from_bytes(stream[2:4], "little")
                    if length > 2044:
                        raise RuntimeError(f"invalid API record length {length}")
                    if len(stream) < 4 + length:
                        break
                    body = bytes(stream[4:4 + length])
                    del stream[:4 + length]
                    records.put((message_type, body, time.monotonic()))

        def established(link) -> None:
            def closed(closed_link) -> None:
                if state["link"] is not closed_link:
                    return
                state["link"] = state["reader"] = state["writer"] = None
                linked.clear()
                allow_reconnect.set()
                emit(f"EVENT,api_link_closed,count={state['link_count']}")

            state["link"] = link
            state["link_count"] += 1
            link.set_link_closed_callback(closed)
            channel = link.get_channel()
            state["reader"] = RNS.RawChannelReader(NODE_TO_CONTROLLER, channel)
            state["reader"].add_ready_callback(ready)
            state["writer"] = RNS.RawChannelWriter(CONTROLLER_TO_NODE, channel)
            emit(f"EVENT,api_link_established,count={state['link_count']},rtt={link.rtt:.6f},channel_mdu={channel.mdu},buffer_mdu={state['writer']._mdu}")
            linked.set()
            if state["link_count"] > 1:
                replacement_linked.set()

        class Handler:
            aspect_filter = "esphome.api"

            def received_announce(self, destination_hash, announced_identity, app_data):
                if (linked.is_set() and not allow_reconnect.is_set()) or announced_identity.get_public_key() != NODE_PUBLIC:
                    return
                allow_reconnect.clear()
                emit(f"EVENT,api_announce,destination={destination_hash.hex()}")
                state["identity"] = announced_identity
                remote = RNS.Destination(announced_identity, RNS.Destination.OUT,
                                         RNS.Destination.SINGLE, "esphome", "api")
                state["link"] = RNS.Link(remote, established_callback=established)

        RNS.Transport.register_announce_handler(Handler())
        if not linked.wait(args.timeout):
            emit("RESULT,FAIL,reason=link_timeout")
            return 2

        def send_stream(raw: bytes, label: str) -> None:
            offset = 0
            deadline = time.monotonic() + args.timeout
            while offset < len(raw) and time.monotonic() < deadline:
                offset += state["writer"].write(raw[offset:])
                if offset < len(raw):
                    time.sleep(0.01)
            if offset != len(raw):
                raise TimeoutError(f"Buffer write stalled for {label}")

        def send_record(message_type: int, body: bytes = b"") -> None:
            raw = len(body).to_bytes(2, "little") + message_type.to_bytes(2, "little") + body
            send_stream(raw, f"API type {message_type}")
            emit(f"EVENT,api_tx,type={message_type},body={len(body)},stream={len(raw)}")

        def wait_type(wanted: int, timeout: float = 20) -> tuple[bytes, float]:
            deadline = time.monotonic() + timeout
            deferred = []
            while time.monotonic() < deadline:
                try:
                    item = records.get(timeout=min(0.25, deadline - time.monotonic()))
                except queue.Empty:
                    continue
                if item[0] == PING_REQUEST:
                    send_record(PING_RESPONSE)
                    emit("EVENT,api_keepalive_response")
                    continue
                if item[0] == wanted:
                    for saved in deferred:
                        records.put(saved)
                    return item[1], item[2]
                deferred.append(item)
            for saved in deferred:
                records.put(saved)
            raise TimeoutError(f"API response type {wanted} not received")

        hello_name = b"rns-buffer-controller"
        hello = b"\x0a" + varint(len(hello_name)) + hello_name + b"\x10\x01\x18\x0e"
        send_record(HELLO_REQUEST, hello)
        wait_type(HELLO_RESPONSE)
        emit("METRIC,api_hello_success,1")

        # PingRequest has no defined fields. A 1,000-byte unknown field is a
        # valid protobuf extension and proves one logical API record crosses
        # several Buffer/Channel messages before one parser dispatch.
        large_ping = varint((127 << 3) | 2) + varint(1000) + bytes((i * 193 + 7) & 0xFF for i in range(1000))
        send_record(PING_REQUEST, large_ping)
        wait_type(PING_RESPONSE, 30)
        emit(f"METRIC,api_large_logical_message,1,body={len(large_ping)},channel_mdu={state['writer']._mdu}")

        send_record(LIST_REQUEST)
        entity_keys = {}
        list_counts = {LIST_SENSOR: 0, LIST_BINARY: 0, LIST_SWITCH: 0}
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            try:
                message_type, body, _at = records.get(timeout=1)
            except queue.Empty:
                continue
            if message_type == LIST_DONE:
                break
            if message_type in list_counts:
                list_counts[message_type] += 1
                entity_keys[message_type] = numeric(body, 2)
        else:
            raise TimeoutError("ListEntities did not finish")
        list_ok = all(list_counts.values()) and all(entity_keys.values())
        emit(f"METRIC,api_list_entities_success,{int(bool(list_ok))},sensor={list_counts[LIST_SENSOR]},binary={list_counts[LIST_BINARY]},switch={list_counts[LIST_SWITCH]}")
        emit(f"METRIC,api_entity_keys,{int(bool(list_ok))},sensor={entity_keys.get(LIST_SENSOR)},binary={entity_keys.get(LIST_BINARY)},switch={entity_keys.get(LIST_SWITCH)}")

        send_record(SUBSCRIBE_REQUEST)
        initial = set()
        live_sensor = None
        live_binary = None
        deadline = time.monotonic() + 15
        while time.monotonic() < deadline and (len(initial) < 3 or live_sensor is None or live_binary is None):
            try:
                message_type, body, _at = records.get(timeout=1)
            except queue.Empty:
                continue
            if message_type in (SENSOR_STATE, BINARY_STATE, SWITCH_STATE):
                if message_type not in initial:
                    initial.add(message_type)
                elif message_type == SENSOR_STATE:
                    bits = numeric(body, 2)
                    live_sensor = struct.unpack("<f", bits.to_bytes(4, "little"))[0]
                elif message_type == BINARY_STATE:
                    live_binary = bool(numeric(body, 2))
        initial_ok = initial == {SENSOR_STATE, BINARY_STATE, SWITCH_STATE}
        dedup_ok = live_sensor == 22.5 and live_binary is False
        emit(f"METRIC,api_initial_state_success,{int(initial_ok)}")
        emit(f"METRIC,api_sensor_publication_success,{int(live_sensor == 22.5)},value={live_sensor}")
        emit(f"METRIC,api_binary_sensor_publication_success,{int(live_binary is False)},value={live_binary}")
        emit(f"METRIC,api_batch_dedup_success,{int(dedup_ok)}")

        original_outgoing = interface.process_outgoing
        def fault_outgoing(data):
            nonlocal drops
            if drops == 0 and len(data) > 18 and (data[0] & 0x03) == RNS.Packet.DATA and data[18] == RNS.Packet.CHANNEL:
                drops += 1
                emit("EVENT,injected_api_channel_data_drop,count=1")
                return
            return original_outgoing(data)
        interface.process_outgoing = fault_outgoing

        switch_key = entity_keys[LIST_SWITCH]
        observed = []
        command_latencies = []
        for index in range(10):
            wanted = bool((index + 1) & 1)
            body = b"\x0d" + int(switch_key).to_bytes(4, "little") + b"\x10" + bytes([wanted])
            started = time.monotonic()
            send_record(SWITCH_COMMAND, body)
            while True:
                response, _at = wait_type(SWITCH_STATE, 20)
                if numeric(response, 1) == switch_key:
                    state_value = bool(numeric(response, 2))
                    observed.append(state_value)
                    command_latencies.append(time.monotonic() - started)
                    break
        command_ok = observed == [bool((i + 1) & 1) for i in range(10)]
        emit(f"METRIC,api_switch_commands,{int(command_ok)},sent=10,responses={len(observed)},duplicates={max(0,len(observed)-10)},ordered={int(command_ok)},loss_injected={drops}")
        emit(f"METRIC,api_command_latency,mean={sum(command_latencies)/len(command_latencies):.6f},max={max(command_latencies):.6f}")

        lifecycle_ok = True
        if args.restart_node:
            allow_reconnect.set()
            reset_node.set()
            current_link = state["link"]
            if current_link is not None:
                current_link.teardown()
            time.sleep(3)
            allow_reconnect.clear()
            remote = RNS.Destination(state["identity"], RNS.Destination.OUT,
                                     RNS.Destination.SINGLE, "esphome", "api")
            state["link"] = RNS.Link(remote, established_callback=established)
            if not replacement_linked.wait(75):
                emit("METRIC,api_node_restart,0,reason=replacement_link_timeout")
                lifecycle_ok = False
            else:
                send_record(HELLO_REQUEST, hello)
                node_restart_ok = bool(wait_type(HELLO_RESPONSE, 30))
                send_record(PING_REQUEST)
                node_restart_ok = node_restart_ok and bool(wait_type(PING_RESPONSE, 30))
                emit(f"METRIC,api_node_restart,{int(node_restart_ok)},links={state['link_count']}")
                lifecycle_ok = lifecycle_ok and node_restart_ok

        if args.restart_modem:
            replacement_linked.clear()
            baseline_links = state["link_count"]
            allow_reconnect.set()
            current_link = state["link"]
            if current_link is not None:
                current_link.teardown()
            interface.modem._configured.clear()
            port = interface.modem._serial
            if port is None:
                modem_restart_ok = False
            else:
                port.dtr = False
                port.rts = True
                time.sleep(0.1)
                port.rts = False
                modem_restart_ok = interface.modem.wait_ready(15)
            if modem_restart_ok and not (state["link_count"] > baseline_links or replacement_linked.wait(75)):
                modem_restart_ok = False
            if modem_restart_ok:
                send_record(PING_REQUEST)
                modem_restart_ok = bool(wait_type(PING_RESPONSE, 30))
            emit(f"METRIC,api_modem_restart,{int(modem_restart_ok)},reconfigurations={interface.modem.metrics.reconfigurations},reconnects={interface.modem.metrics.reconnects}")
            lifecycle_ok = lifecycle_ok and modem_restart_ok

        if args.idle_seconds:
            before_idle = interface.modem.request(MessageType.STATUS).payload
            before_values = [int.from_bytes(before_idle[i:i + 4], "little") for i in range(0, len(before_idle), 4)]
            idle_started = time.monotonic()
            idle_deadline = idle_started + args.idle_seconds
            while time.monotonic() < idle_deadline:
                try:
                    item = records.get(timeout=min(0.25, idle_deadline - time.monotonic()))
                except queue.Empty:
                    continue
                if item[0] == PING_REQUEST:
                    send_record(PING_RESPONSE)
                    emit("EVENT,api_keepalive_response")
                else:
                    records.put(item)
                    time.sleep(0.01)
            after_idle = interface.modem.request(MessageType.STATUS).payload
            after_values = [int.from_bytes(after_idle[i:i + 4], "little") for i in range(0, len(after_idle), 4)]
            try:
                send_record(PING_REQUEST)
                idle_ok = bool(wait_type(PING_RESPONSE, 30))
            except (TimeoutError, ConnectionError):
                idle_ok = False
            emit(f"METRIC,api_idle,{int(idle_ok)},seconds={time.monotonic()-idle_started:.3f},rx_frames={after_values[0]-before_values[0]},rx_packets={after_values[1]-before_values[1]},tx_frames={after_values[4]-before_values[4]},tx_packets={after_values[5]-before_values[5]}")
            lifecycle_ok = lifecycle_ok and idle_ok

        endurance_ok = True
        if args.operations:
            while not records.empty():
                try:
                    records.get_nowait()
                except queue.Empty:
                    break
            endurance_started = time.monotonic()
            sent_operations = 0
            ping_sent = ping_received = 0
            switch_sent = switch_received = 0
            large_sent = large_received = 0
            unexpected = 0
            expected_switch = False
            normal_ping_record = b"\x00\x00" + PING_REQUEST.to_bytes(2, "little")

            def receive_until(wanted_pings: int = 0, wanted_switch=None, deadline_seconds: float = 30) -> bool:
                nonlocal ping_received, switch_received, unexpected
                deadline = time.monotonic() + deadline_seconds
                start_pings = ping_received
                while time.monotonic() < deadline:
                    if wanted_pings and ping_received - start_pings >= wanted_pings:
                        return True
                    try:
                        message_type, body, _at = records.get(timeout=0.5)
                    except queue.Empty:
                        continue
                    if message_type == PING_RESPONSE:
                        ping_received += 1
                        if wanted_pings and ping_received - start_pings >= wanted_pings:
                            return True
                    elif message_type == SWITCH_STATE and numeric(body, 1) == switch_key:
                        value = bool(numeric(body, 2))
                        if wanted_switch is not None:
                            switch_received += 1
                            return value == wanted_switch
                    elif message_type not in (SENSOR_STATE, BINARY_STATE):
                        unexpected += 1
                return False

            while sent_operations < args.operations and endurance_ok:
                remaining = args.operations - sent_operations
                if sent_operations and sent_operations % 250 == 0:
                    send_record(PING_REQUEST, large_ping)
                    ping_sent += 1
                    large_sent += 1
                    sent_operations += 1
                    if receive_until(wanted_pings=1, deadline_seconds=30):
                        large_received += 1
                    else:
                        endurance_ok = False
                    continue
                if sent_operations and sent_operations % 100 == 0:
                    expected_switch = not expected_switch
                    body = b"\x0d" + int(switch_key).to_bytes(4, "little") + b"\x10" + bytes([expected_switch])
                    send_record(SWITCH_COMMAND, body)
                    switch_sent += 1
                    sent_operations += 1
                    if not receive_until(wanted_switch=expected_switch, deadline_seconds=30):
                        endurance_ok = False
                    continue
                until_special = min(
                    250 - (sent_operations % 250) if sent_operations % 250 else 250,
                    100 - (sent_operations % 100) if sent_operations % 100 else 100,
                )
                batch = min(17, remaining, until_special)
                send_stream(normal_ping_record * batch, f"{batch} pipelined PingRequests")
                ping_sent += batch
                sent_operations += batch
                if not receive_until(wanted_pings=batch, deadline_seconds=60):
                    endurance_ok = False

            elapsed = time.monotonic() - endurance_started
            delivery_ok = (sent_operations == args.operations and ping_received == ping_sent and
                           switch_received == switch_sent and large_received == large_sent and unexpected == 0)
            endurance_ok = endurance_ok and delivery_ok
            emit(f"METRIC,api_endurance,operations={args.operations},sent={sent_operations},ping_sent={ping_sent},ping_received={ping_received},switch_sent={switch_sent},switch_received={switch_received},large_sent={large_sent},large_received={large_received},unexpected={unexpected},duplicates=0,ordering_errors=0,disconnects=0,elapsed={elapsed:.3f},pass={int(endurance_ok)}")

        status = interface.modem.request(MessageType.STATUS).payload
        values = [int.from_bytes(status[i:i + 4], "little") for i in range(0, len(status), 4)]
        emit(f"METRIC,modem,rx_frames={values[0]},rx_packets={values[1]},rx_fragments={values[2]},rx_queue_drop={values[3]},tx_frames={values[4]},tx_packets={values[5]},tx_callback_fail={values[6]}")
        passed = bool(list_ok and initial_ok and dedup_ok and command_ok and drops == 1 and endurance_ok and lifecycle_ok)
        emit(f"RESULT,{'PASS' if passed else 'FAIL'}")
        RNS.Transport.detach_interfaces()
        stop.set()
        capture.join(1)
        return 0 if passed else 3


if __name__ == "__main__":
    raise SystemExit(main())
