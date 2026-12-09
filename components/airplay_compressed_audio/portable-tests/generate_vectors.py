#!/usr/bin/env python3
"""Regenerate fixed transport vectors with PyCA, independently of the C module.

This is a development utility, not a test dependency or a production encoder.
See fixtures/README.md for the independently encoded raw AAC access unit.
"""
from pathlib import Path
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305

ROOT = Path(__file__).resolve().parent
KEY = bytes(range(32))
HEADER = bytes.fromhex("8060fffe0102030411223344")
AAC = (ROOT / "fixtures/aac_lc_48k_stereo.au").read_bytes()


def c_bytes(data):
    return "\n".join(
        "    " + ", ".join(f"0x{x:02x}" for x in data[i:i + 12]) + ","
        for i in range(0, len(data), 12)
    )


def seal(nonce, payload):
    suffix = nonce.to_bytes(8, "little")
    sealed = ChaCha20Poly1305(KEY).encrypt(bytes(4) + suffix, payload, HEADER[4:12])
    return HEADER + sealed + suffix


def main():
    chunks = [
        "/* Generated with PyCA cryptography, not the C module. GPL-3.0-or-later. */",
        "#pragma once\n#include <stdint.h>\n#include <stddef.h>",
        "static const uint8_t golden_key[] = {\n" + c_bytes(KEY) + "\n};",
        "static const uint8_t golden_aac[] = {\n" + c_bytes(AAC) + "\n};",
    ]
    counters = [0, 1, 2, 3, 10, 63, 64, 65, 66, 99, 100, 101, 102,
                127, 128, 129, (1 << 64) - 2, (1 << 64) - 1]
    for i, nonce in enumerate(counters):
        chunks.append(f"static const uint8_t golden_wire_{i}[] = {{\n" +
                      c_bytes(seal(nonce, AAC)) + "\n};")
    chunks.append("static const struct { uint64_t nonce; const uint8_t *wire; size_t size; } golden[] = {")
    chunks.extend(f"    {{ UINT64_C({n}), golden_wire_{i}, sizeof(golden_wire_{i}) }},"
                  for i, n in enumerate(counters))
    chunks.append("};")
    for n in [1, 5, 127, 4060]:
        payload = bytes((i * 29 + 7) & 255 for i in range(n))
        chunks.append(f"static const uint8_t golden_length_{n}[] = {{\n" +
                      c_bytes(seal(7, payload)) + "\n};")
    (ROOT / "golden_vectors.h").write_text("\n\n".join(chunks) + "\n")


if __name__ == "__main__":
    main()
