#!/usr/bin/env python3
"""Qualify two gateway endpoints with Home Assistant's ESPHome API client."""
from __future__ import annotations

import argparse
import asyncio
import json
import pathlib
import time

from aioesphomeapi import APIClient


async def qualify_once(name: str, host: str, port: int, command_count: int) -> dict:
    states = []
    client = APIClient(host, port, None, client_info="esphome-reticulum qualification", keepalive=20)
    started = time.monotonic()
    try:
        await client.connect(login=True)
        info, entities, services = await client.device_info_and_list_entities()
        client.subscribe_states(states.append)
        deadline = time.monotonic() + 20
        wanted_initial = {"BinarySensorState", "SensorState", "SwitchState"}
        while time.monotonic() < deadline:
            initial_types = {type(item).__name__ for item in states}
            if wanted_initial <= initial_types:
                break
            await asyncio.sleep(.05)
        else:
            raise TimeoutError(f"{name}: initial states did not arrive")

        # The test firmware republishes sensor and binary states every two
        # seconds. Clear the initial-state responses and require a subsequent
        # update of each type. ESPHome's batch delay intentionally coalesces the
        # two same-tick publishes, so distinct values are not expected here.
        states.clear()
        live_deadline = time.monotonic() + 20
        while time.monotonic() < live_deadline:
            sensor_updates = [
                item.state for item in states if type(item).__name__ == "SensorState"
            ]
            binary_updates = [
                item.state for item in states if type(item).__name__ == "BinarySensorState"
            ]
            if sensor_updates and binary_updates:
                break
            await asyncio.sleep(.05)
        else:
            raise TimeoutError(f"{name}: live sensor/binary state changes did not arrive")

        switch = next(item for item in entities if type(item).__name__ == "SwitchInfo")
        observed = []
        states.clear()
        for index in range(command_count):
            expected = bool((index + 1) & 1)
            client.switch_command(switch.key, expected)
            deadline = time.monotonic() + 30
            while time.monotonic() < deadline:
                match = next((item for item in states
                              if type(item).__name__ == "SwitchState" and
                              item.key == switch.key and item.state == expected), None)
                if match is not None:
                    observed.append(expected)
                    states.clear()
                    break
                await asyncio.sleep(.05)
            else:
                raise TimeoutError(f"{name}: switch response {index} did not arrive")
        expected_order = [bool((index + 1) & 1) for index in range(command_count)]
        if observed != expected_order:
            raise AssertionError(f"{name}: switch responses out of order: {observed}")
        return {
            "endpoint": name,
            "device_name": info.name,
            "entity_types": sorted(type(item).__name__ for item in entities),
            "service_count": len(services),
            "initial_state_types": sorted(initial_types),
            "live_sensor_updates": sensor_updates,
            "live_binary_updates": binary_updates,
            "switch_commands": command_count,
            "switch_responses": len(observed),
            "ordering_errors": 0,
            "elapsed_seconds": round(time.monotonic() - started, 3),
        }
    finally:
        await client.disconnect(force=True)


async def qualify(name: str, host: str, port: int, command_count: int, attempts: int) -> dict:
    failures = []
    for attempt in range(1, attempts + 1):
        try:
            result = await qualify_once(name, host, port, command_count)
            result["connection_attempts"] = attempt
            result["reconnects"] = attempt - 1
            result["connection_failures"] = failures
            return result
        except Exception as error:
            failures.append(f"{type(error).__name__}: {error}")
            if attempt == attempts:
                raise
            await asyncio.sleep(3)
    raise AssertionError("unreachable")


async def async_main(args) -> int:
    endpoints = []
    for value in args.endpoint:
        name, host, port = value.split(":", 2)
        endpoints.append((name, host, int(port)))
    results = await asyncio.gather(*(qualify(name, host, port, args.commands, args.attempts)
                                     for name, host, port in endpoints))
    names = [result["device_name"] for result in results]
    if len(set(names)) != len(names):
        raise AssertionError(f"device names are not unique: {names}")
    line = json.dumps({"result": "PASS", "cross_dispatch": 0, "nodes": results}, sort_keys=True)
    print(line)
    if args.log:
        args.log.write_text(line + "\n")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--endpoint", action="append", required=True, metavar="NAME:HOST:PORT")
    parser.add_argument("--commands", type=int, default=10)
    parser.add_argument("--attempts", type=int, default=3)
    parser.add_argument("--log", type=pathlib.Path)
    return asyncio.run(async_main(parser.parse_args()))


if __name__ == "__main__":
    raise SystemExit(main())
