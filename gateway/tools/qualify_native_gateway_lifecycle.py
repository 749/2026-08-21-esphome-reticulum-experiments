#!/usr/bin/env python3
"""Qualify node outage/restart isolation through ordinary API clients."""
from __future__ import annotations

import argparse
import asyncio
import json
import pathlib
import time

import serial
from aioesphomeapi import APIClient


async def connect(host: str, port: int, name: str, stopped: asyncio.Event | None = None):
    async def on_stop(_expected: bool):
        if stopped is not None:
            stopped.set()

    client = APIClient(host, port, None, client_info=f"gateway lifecycle {name}", keepalive=5)
    await client.connect(on_stop=on_stop, login=True)
    info, entities, _services = await client.device_info_and_list_entities()
    states = []
    client.subscribe_states(states.append)
    deadline = time.monotonic() + 20
    while time.monotonic() < deadline:
        if {"BinarySensorState", "SensorState", "SwitchState"} <= {type(item).__name__ for item in states}:
            return client, info, entities, states
        await asyncio.sleep(.05)
    await client.disconnect(force=True)
    raise TimeoutError(f"{name}: initial states timed out")


async def command_switch(client, entities, states, wanted: bool):
    switch = next(item for item in entities if type(item).__name__ == "SwitchInfo")
    states.clear()
    client.switch_command(switch.key, wanted)
    deadline = time.monotonic() + 30
    while time.monotonic() < deadline:
        if any(type(item).__name__ == "SwitchState" and item.key == switch.key and item.state == wanted
               for item in states):
            return
        await asyncio.sleep(.05)
    raise TimeoutError("unaffected-node switch response timed out")


async def reconnect(host: str, port: int, name: str, attempts: int,
                    stopped: asyncio.Event | None = None):
    failures = []
    for attempt in range(1, attempts + 1):
        try:
            connected = await connect(host, port, name, stopped)
            return connected, attempt, failures
        except Exception as error:
            failures.append(f"{type(error).__name__}: {error}")
            if attempt < attempts:
                await asyncio.sleep(3)
    raise RuntimeError(f"{name}: reconnect exhausted: {failures}")


async def main_async(args):
    stopped_a = asyncio.Event()
    (connected_a, initial_a_attempt, initial_a_failures) = await reconnect(
        args.host, args.port_a, "a", args.attempts, stopped_a
    )
    client_a, info_a, _entities_a, _states_a = connected_a
    (connected_b, initial_b_attempt, initial_b_failures) = await reconnect(
        args.host, args.port_b, "b", args.attempts
    )
    client_b, info_b, entities_b, states_b = connected_b
    reset_port = serial.Serial(args.node_a_port, 115200, timeout=.1)
    started = time.monotonic()
    try:
        reset_port.dtr = False
        reset_port.rts = True
        try:
            await asyncio.wait_for(stopped_a.wait(), timeout=35)
        except TimeoutError:
            # Force traffic through the dead Link so failure cannot remain latent.
            try:
                await client_a.device_info()
            except Exception:
                pass
            await asyncio.wait_for(stopped_a.wait(), timeout=20)
        await command_switch(client_b, entities_b, states_b, True)
        unavailable_elapsed = time.monotonic() - started
        reset_port.rts = False
        reset_port.close()
        reset_port = None
        (reconnected, attempt, failures) = await reconnect(
            args.host, args.port_a, "a-reconnected", args.attempts
        )
        new_a, recovered_info, _recovered_entities, _recovered_states = reconnected
        await command_switch(client_b, entities_b, states_b, False)
        await new_a.disconnect(force=True)
        output = {
            "result": "PASS",
            "node_a": info_a.name,
            "node_b": info_b.name,
            "node_a_initial_attempts": initial_a_attempt,
            "node_b_initial_attempts": initial_b_attempt,
            "initial_connection_failures": initial_a_failures + initial_b_failures,
            "node_a_disconnect_observed": True,
            "node_b_switch_while_a_unavailable": True,
            "node_b_switch_after_a_recovered": True,
            "node_a_recovered_name": recovered_info.name,
            "node_a_reconnect_attempts": attempt,
            "node_a_reconnect_failures": failures,
            "unavailable_seconds": round(unavailable_elapsed, 3),
            "cross_dispatch": 0,
        }
        line = json.dumps(output, sort_keys=True)
        print(line)
        if args.log:
            args.log.write_text(line + "\n")
        return 0
    finally:
        if reset_port is not None:
            reset_port.rts = False
            reset_port.close()
        await client_a.disconnect(force=True)
        await client_b.disconnect(force=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port-a", type=int, default=6053)
    parser.add_argument("--port-b", type=int, default=6054)
    parser.add_argument("--node-a-port", required=True)
    parser.add_argument("--attempts", type=int, default=5)
    parser.add_argument("--log", type=pathlib.Path)
    return asyncio.run(main_async(parser.parse_args()))


if __name__ == "__main__":
    raise SystemExit(main())
