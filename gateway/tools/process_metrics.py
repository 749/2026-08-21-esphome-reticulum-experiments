#!/usr/bin/env python3
"""Capture Linux gateway process resource counters from procfs."""
from __future__ import annotations

import argparse
import json
import pathlib


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--pid", type=int, required=True)
    parser.add_argument("--label", required=True)
    parser.add_argument("--log", type=pathlib.Path, required=True)
    args = parser.parse_args()
    root = pathlib.Path("/proc") / str(args.pid)
    status = {}
    for line in (root / "status").read_text().splitlines():
        if ":" in line:
            key, value = line.split(":", 1)
            status[key] = value.strip()
    output = {
        "label": args.label,
        "pid": args.pid,
        "rss_kib": int(status["VmRSS"].split()[0]),
        "rss_high_water_kib": int(status["VmHWM"].split()[0]),
        "threads": int(status["Threads"]),
        "open_file_descriptors": len(list((root / "fd").iterdir())),
    }
    line = json.dumps(output, sort_keys=True)
    print(line)
    args.log.write_text(line + "\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
