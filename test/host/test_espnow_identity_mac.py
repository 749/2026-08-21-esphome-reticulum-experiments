#!/usr/bin/env python3
"""Validate the independent Python reference against committed vectors."""

import csv
import importlib.util
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location(
    "derive_espnow_mac", ROOT / "tools" / "derive_espnow_mac.py"
)
assert SPEC and SPEC.loader
MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)

with (ROOT / "test" / "vectors" / "espnow_mac_v1.csv").open(
    newline="", encoding="utf-8"
) as source:
    rows = list(csv.DictReader(source))

assert len(rows) >= 3
logical_values = set()
for row in rows:
    public_identity = bytes.fromhex(row["public_identity_hex"])
    digest, logical = MODULE.derive(public_identity)
    assert digest.hex() == row["digest_hex"]
    assert MODULE.format_mac(logical) == row["logical_mac"]
    assert MODULE.format_mac(MODULE.alias(logical, 0)) == row["complete_mac"]
    assert MODULE.format_mac(MODULE.alias(logical, 1)) == row["start_mac"]
    assert MODULE.format_mac(MODULE.alias(logical, 2)) == row["continuation_mac"]
    logical_values.add(logical)

assert len(logical_values) == len(rows)
print("PASS Python reference matches ESP-NOW MAC V1 vectors")
