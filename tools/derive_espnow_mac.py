#!/usr/bin/env python3
"""Reference implementation of ESP-NOW identity-derived addressing V1."""

from __future__ import annotations

import argparse
import hashlib

DOMAIN = b"esphome-reticulum/espnow-mac/v1"
PUBLIC_IDENTITY_BYTES = 64


def derive(public_identity: bytes) -> tuple[bytes, bytes]:
    if len(public_identity) != PUBLIC_IDENTITY_BYTES:
        raise ValueError("canonical Reticulum public identity must be 64 bytes")
    digest = hashlib.sha256(DOMAIN + public_identity).digest()
    logical = bytearray(digest[:6])
    logical[0] = (logical[0] & 0xFC) | 0x02
    logical[5] &= 0xFC
    return digest, bytes(logical)


def alias(logical: bytes, role: int) -> bytes:
    value = bytearray(logical)
    value[5] = (value[5] & 0xFC) | role
    return bytes(value)


def format_mac(value: bytes) -> str:
    return ":".join(f"{octet:02x}" for octet in value)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("public_identity_hex")
    args = parser.parse_args()
    try:
        public_identity = bytes.fromhex(args.public_identity_hex)
        digest, logical = derive(public_identity)
    except ValueError as error:
        parser.error(str(error))
    print(f"public_identity={public_identity.hex()}")
    print(f"digest={digest.hex()}")
    print(f"logical={format_mac(logical)}")
    print(f"complete={format_mac(alias(logical, 0))}")
    print(f"start={format_mac(alias(logical, 1))}")
    print(f"continuation={format_mac(alias(logical, 2))}")


if __name__ == "__main__":
    main()
