#!/usr/bin/env python3
"""Builds an ESP-IDF 4.4 certificate bundle (esp_crt_bundle) from PEM files
with many certificates, e.g. the Mozilla list (cacert.pem from curl.se).

Usage:  python tools/gen_crt_bundle.py cacert.pem tools/legacy_roots.pem
        (any number of PEM files; output: data/cert/x509_crt_bundle.bin)
legacy_roots.pem holds older root certificates removed by Mozilla in 2026
that many servers still rely on (e.g. DigiCert Global Root CA).
Requires: pip install cryptography
"""
import struct
import sys
from cryptography import x509
from cryptography.hazmat.primitives import serialization


def main():
    srcs = sys.argv[1:] or ["cacert.pem", "tools/legacy_roots.pem"]
    dst = "data/cert/x509_crt_bundle.bin"
    data = b""
    for src in srcs:
        with open(src, "rb") as f:
            data += f.read() + b"\n"
    certs = []
    for block in data.split(b"-----END CERTIFICATE-----"):
        start = block.find(b"-----BEGIN CERTIFICATE-----")
        if start < 0:
            continue
        pem = block[start:] + b"-----END CERTIFICATE-----\n"
        try:
            certs.append(x509.load_pem_x509_certificate(pem))
        except ValueError:
            pass
    entries = []
    seen = set()
    for c in certs:
        if c.subject.public_bytes() in seen:
            continue
        seen.add(c.subject.public_bytes())
        name = c.subject.public_bytes()
        key = c.public_key().public_bytes(serialization.Encoding.DER,
                                           serialization.PublicFormat.SubjectPublicKeyInfo)
        entries.append((name, key))
    entries.sort(key=lambda e: e[0])          # esp_crt_bundle does a binary search by name
    out = struct.pack(">H", len(entries))
    for name, key in entries:
        out += struct.pack(">HH", len(name), len(key)) + name + key
    with open(dst, "wb") as f:
        f.write(out)
    print(f"{len(entries)} certificates -> {dst} ({len(out)} B)")


if __name__ == "__main__":
    main()
