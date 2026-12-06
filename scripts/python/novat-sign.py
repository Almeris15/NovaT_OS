#!/usr/bin/env python3
"""NovaT_OS Secure Boot (T0) signing tool.

Self-contained RSA-2048 / SHA-256 signing for the kernel image. The tool has no
third-party dependencies so it runs in the pinned build container and on a
developer workstation with nothing but CPython.

Subcommands
-----------
  keygen        Generate an RSA-2048 key pair (<name>.key private, <name>.pub public).
  sign          Produce a NovaT signature blob over a kernel image.
  verify        Verify a kernel image against a signature blob and a key.
  pubkey-header Emit the C header the UEFI loader compiles in (trusted key).
  self-test     keygen -> sign -> verify -> tamper -> reject, without touching the repo.

Key files are small JSON documents. The private key holds p, q and d; the public
key holds only n and e. See docs/reference/SECURE_BOOT.md for the storage and
rotation rules.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import secrets
import struct
import sys
from pathlib import Path

KEY_FORMAT = "novat-rsa-key"
KEY_VERSION = 1
ALGORITHM = "rsa2048-sha256"
MODULUS_BYTES = 256
DEFAULT_E = 65537

SIG_MAGIC = b"NSIG"
SIG_VERSION = 1
SIG_ALG_RSA2048_SHA256 = 1
SIG_HEADER_SIZE = 16
SIG_BLOB_SIZE = SIG_HEADER_SIZE + MODULUS_BYTES

# DER-encoded DigestInfo prefix for SHA-256 (RFC 8017, section 9.2 note 1).
SHA256_DIGEST_INFO = bytes.fromhex("3031300d060960864801650304020105000420")


class SignError(Exception):
    pass


# --------------------------------------------------------------------------
# RSA key generation
# --------------------------------------------------------------------------

_SMALL_PRIMES = [
    p for p in range(3, 2000) if all(p % d for d in range(2, int(p**0.5) + 1))
]


def _is_probable_prime(value: int, rounds: int = 32) -> bool:
    if value < 2:
        return False
    for prime in _SMALL_PRIMES:
        if value % prime == 0:
            return value == prime
    d = value - 1
    shift = 0
    while d % 2 == 0:
        d //= 2
        shift += 1
    for _ in range(rounds):
        base = secrets.randbelow(value - 3) + 2
        x = pow(base, d, value)
        if x in (1, value - 1):
            continue
        for _ in range(shift - 1):
            x = pow(x, 2, value)
            if x == value - 1:
                break
        else:
            return False
    return True


def _generate_prime(bits: int) -> int:
    while True:
        candidate = secrets.randbits(bits)
        candidate |= (1 << (bits - 1)) | (1 << (bits - 2)) | 1
        if _is_probable_prime(candidate):
            return candidate


def generate_key(bits: int = 2048) -> dict:
    if bits % 256 != 0 or bits < 1024:
        raise SignError("key size must be a multiple of 256 bits and at least 1024")
    half = bits // 2
    while True:
        p = _generate_prime(half)
        q = _generate_prime(half)
        if p == q:
            continue
        n = p * q
        if n.bit_length() != bits:
            continue
        lam = (p - 1) * (q - 1) // _gcd(p - 1, q - 1)
        if _gcd(DEFAULT_E, lam) != 1:
            continue
        d = pow(DEFAULT_E, -1, lam)
        key_id = int.from_bytes(
            hashlib.sha256(n.to_bytes(bits // 8, "big")).digest()[:4], "big"
        )
        return {
            "format": KEY_FORMAT,
            "version": KEY_VERSION,
            "algorithm": ALGORITHM,
            "bits": bits,
            "key_id": key_id,
            "n": f"{n:x}",
            "e": DEFAULT_E,
            "d": f"{d:x}",
            "p": f"{p:x}",
            "q": f"{q:x}",
        }


def _gcd(a: int, b: int) -> int:
    while b:
        a, b = b, a % b
    return a


def public_key(key: dict) -> dict:
    return {
        "format": KEY_FORMAT,
        "version": KEY_VERSION,
        "algorithm": key["algorithm"],
        "bits": key["bits"],
        "key_id": key["key_id"],
        "n": key["n"],
        "e": key["e"],
    }


def load_key(path: Path) -> dict:
    try:
        key = json.loads(Path(path).read_text())
    except FileNotFoundError as exc:
        raise SignError(f"key file not found: {path}") from exc
    except json.JSONDecodeError as exc:
        raise SignError(f"key file is not valid JSON: {path}") from exc
    if key.get("format") != KEY_FORMAT or key.get("version") != KEY_VERSION:
        raise SignError(f"unsupported key format in {path}")
    if key.get("algorithm") != ALGORITHM:
        raise SignError(f"unsupported key algorithm {key.get('algorithm')!r} in {path}")
    if int(key["n"], 16).bit_length() > MODULUS_BYTES * 8:
        raise SignError(f"key modulus is larger than {MODULUS_BYTES * 8} bits: {path}")
    return key


# --------------------------------------------------------------------------
# PKCS#1 v1.5 / SHA-256
# --------------------------------------------------------------------------


def encode_digest(digest: bytes) -> bytes:
    if len(digest) != 32:
        raise SignError("SHA-256 digest must be 32 bytes")
    tail = SHA256_DIGEST_INFO + digest
    padding = MODULUS_BYTES - 3 - len(tail)
    if padding < 8:
        raise SignError("modulus too small for the SHA-256 DigestInfo")
    return b"\x00\x01" + b"\xff" * padding + b"\x00" + tail


def sign_bytes(key: dict, message: bytes) -> bytes:
    n = int(key["n"], 16)
    d = int(key["d"], 16)
    encoded = encode_digest(hashlib.sha256(message).digest())
    value = int.from_bytes(encoded, "big")
    if value >= n:
        raise SignError("encoded digest does not fit the modulus")
    signature = pow(value, d, n)
    return signature.to_bytes(MODULUS_BYTES, "big")


def verify_bytes(key: dict, message: bytes, signature: bytes) -> bool:
    n = int(key["n"], 16)
    e = int(key["e"])
    if len(signature) != MODULUS_BYTES:
        return False
    value = int.from_bytes(signature, "big")
    if value >= n:
        return False
    recovered = pow(value, e, n).to_bytes(MODULUS_BYTES, "big")
    return secrets.compare_digest(
        recovered, encode_digest(hashlib.sha256(message).digest())
    )


# --------------------------------------------------------------------------
# Signature blob
# --------------------------------------------------------------------------


def build_blob(key: dict, message: bytes) -> bytes:
    signature = sign_bytes(key, message)
    header = SIG_MAGIC + struct.pack(
        "<HHII", SIG_VERSION, SIG_ALG_RSA2048_SHA256, len(message), int(key["key_id"])
    )
    blob = header + signature
    assert len(blob) == SIG_BLOB_SIZE, len(blob)
    return blob


def parse_blob(blob: bytes) -> tuple[int, int]:
    if len(blob) != SIG_BLOB_SIZE:
        raise SignError(
            f"signature blob must be {SIG_BLOB_SIZE} bytes, got {len(blob)}"
        )
    if blob[:4] != SIG_MAGIC:
        raise SignError("signature blob magic is not NSIG")
    version, algorithm, image_size, _key_id = struct.unpack_from("<HHII", blob, 4)
    if version != SIG_VERSION:
        raise SignError(f"unsupported signature blob version {version}")
    if algorithm != SIG_ALG_RSA2048_SHA256:
        raise SignError(f"unsupported signature algorithm {algorithm}")
    return algorithm, image_size


def verify_blob(key: dict, message: bytes, blob: bytes) -> None:
    _algorithm, image_size = parse_blob(blob)
    if image_size != len(message):
        raise SignError(
            f"signature covers {image_size} bytes but the image is {len(message)} bytes"
        )
    if not verify_bytes(key, message, blob[SIG_HEADER_SIZE:]):
        raise SignError("signature verification failed")
    key_id = int(key["key_id"])
    if int.from_bytes(blob[12:16], "little") != key_id:
        raise SignError("signature was produced with a different key id")


# --------------------------------------------------------------------------
# C header generation
# --------------------------------------------------------------------------


def render_header(key: dict, guard: str) -> str:
    modulus = int(key["n"], 16).to_bytes(MODULUS_BYTES, "big")
    rows = []
    for offset in range(0, MODULUS_BYTES, 12):
        chunk = modulus[offset : offset + 12]
        rows.append("    " + ", ".join(f"0x{byte:02x}" for byte in chunk) + ",")
    return (
        "/* Generated by scripts/python/novat-sign.py -- do not edit.\n"
        " * Project-owned kernel signing key compiled into the UEFI loader. */\n"
        f"#ifndef {guard}\n"
        f"#define {guard}\n"
        "\n"
        f"#define NOVAT_KERNEL_KEY_ID 0x{int(key['key_id']):08x}U\n"
        f"#define NOVAT_KERNEL_KEY_BITS {int(key['bits'])}\n"
        f"#define NOVAT_KERNEL_KEY_BYTES {MODULUS_BYTES}\n"
        "\n"
        "static const unsigned char novat_kernel_key_modulus[NOVAT_KERNEL_KEY_BYTES] = {\n"
        + "\n".join(rows)
        + "\n"
        "};\n"
        "\n"
        f"#endif /* {guard} */\n"
    )


# --------------------------------------------------------------------------
# CLI
# --------------------------------------------------------------------------


def cmd_keygen(args: argparse.Namespace) -> int:
    private_path = Path(args.out)
    public_path = Path(args.pub) if args.pub else private_path.with_suffix(".pub")
    if private_path.exists() and not args.force:
        raise SignError(
            f"refusing to overwrite existing key: {private_path} (use --force)"
        )
    key = generate_key(args.bits)
    private_path.parent.mkdir(parents=True, exist_ok=True)
    private_path.write_text(json.dumps(key, indent=2) + "\n")
    try:
        os.chmod(private_path, 0o600)
    except OSError:
        pass
    public_path.write_text(json.dumps(public_key(key), indent=2) + "\n")
    print(f"[secureboot] generated {args.bits}-bit key id=0x{key['key_id']:08x}")
    print(f"[secureboot] private key: {private_path} (mode 0600)")
    print(f"[secureboot] public key:  {public_path}")
    return 0


def cmd_sign(args: argparse.Namespace) -> int:
    key = load_key(args.key)
    if "d" not in key:
        raise SignError(f"{args.key} is a public key; signing needs the private key")
    message = Path(args.input).read_bytes()
    blob = build_blob(key, message)
    output = Path(args.output)
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(blob)
    print(f"[secureboot] signed {args.input} ({len(message)} bytes) -> {output}")
    print(
        f"[secureboot] sha256={hashlib.sha256(message).hexdigest()} key_id=0x{int(key['key_id']):08x}"
    )
    return 0


def cmd_verify(args: argparse.Namespace) -> int:
    key = load_key(args.key)
    message = Path(args.input).read_bytes()
    blob = Path(args.sig).read_bytes()
    verify_blob(key, message, blob)
    print(
        f"[secureboot] verified {args.input} ({len(message)} bytes) with key id=0x{int(key['key_id']):08x}"
    )
    return 0


def cmd_pubkey_header(args: argparse.Namespace) -> int:
    key = load_key(args.key)
    guard = args.guard
    output = Path(args.out)
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(render_header(key, guard))
    print(
        f"[secureboot] wrote trusted key header {output} (key id=0x{int(key['key_id']):08x})"
    )
    return 0


def cmd_self_test(args: argparse.Namespace) -> int:
    key = generate_key(2048)
    message = b"NovaT_OS secure boot self-test kernel image" * 64
    blob = build_blob(key, message)
    verify_blob(key, message, blob)
    print("[secureboot] self-test: signature verified")

    tampered = bytearray(message)
    tampered[0] ^= 0x01
    try:
        verify_blob(key, bytes(tampered), blob)
    except SignError:
        print("[secureboot] self-test: modified image rejected")
    else:
        raise SignError("self-test: modified image was accepted")

    other = generate_key(2048)
    try:
        verify_blob(other, message, blob)
    except SignError:
        print("[secureboot] self-test: wrong key rejected")
    else:
        raise SignError("self-test: signature accepted under the wrong key")

    truncated = blob[:-1]
    try:
        parse_blob(truncated)
    except SignError:
        print("[secureboot] self-test: truncated blob rejected")
    else:
        raise SignError("self-test: truncated blob was accepted")

    header = render_header(key, "NOVAT_TRUSTED_KERNEL_KEY_H")
    assert (
        "novat_kernel_key_modulus" in header
        and f"0x{int(key['key_id']):08x}U" in header
    )
    print("[secureboot] self-test: C header rendered")
    print("[secureboot] self-test: PASS")
    return 0


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    subparsers = parser.add_subparsers(dest="command", required=True)

    keygen = subparsers.add_parser("keygen", help="generate an RSA key pair")
    keygen.add_argument("--out", required=True, help="private key output path")
    keygen.add_argument("--pub", help="public key output path (default: <out>.pub)")
    keygen.add_argument("--bits", type=int, default=2048)
    keygen.add_argument(
        "--force", action="store_true", help="overwrite an existing key"
    )
    keygen.set_defaults(func=cmd_keygen)

    sign = subparsers.add_parser("sign", help="sign a kernel image")
    sign.add_argument("--key", required=True)
    sign.add_argument("--input", required=True)
    sign.add_argument("--output", required=True)
    sign.set_defaults(func=cmd_sign)

    verify = subparsers.add_parser("verify", help="verify a kernel image")
    verify.add_argument("--key", required=True)
    verify.add_argument("--input", required=True)
    verify.add_argument("--sig", required=True)
    verify.set_defaults(func=cmd_verify)

    header = subparsers.add_parser(
        "pubkey-header", help="emit the loader's trusted key header"
    )
    header.add_argument("--key", required=True)
    header.add_argument("--out", required=True)
    header.add_argument("--guard", default="NOVAT_TRUSTED_KERNEL_KEY_H")
    header.set_defaults(func=cmd_pubkey_header)

    selftest = subparsers.add_parser(
        "self-test", help="exercise keygen, sign and verify"
    )
    selftest.set_defaults(func=cmd_self_test)

    args = parser.parse_args(argv)
    try:
        return args.func(args)
    except SignError as exc:
        print(f"[secureboot] ERROR: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
