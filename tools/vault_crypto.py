#!/usr/bin/env python3
"""Encrypt one release package for the pinned archive recipient.

Anyone with the public key can make a new envelope. Keep verifying the trusted
reservation, build inputs and fleet signature independently of decryption.
"""
import argparse
import os
from pathlib import Path
import re
import struct

from cryptography.exceptions import InvalidTag, UnsupportedAlgorithm
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, x25519
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from cryptography.hazmat.primitives.kdf.hkdf import HKDF

PUBLIC_FILE = Path(__file__).with_name("vault_public.txt")
MAGIC = b"MTGVAULT1"
KINDS = {"unsigned": 1, "signed": 2}
# Magic, kind, uint32 version, raw Git SHA-1, ephemeral X25519 public key, nonce.
HEADER = struct.Struct(">9sBI20s32s12s")
DOMAIN = b"mistaboom/mtg-tracker firmware vault v1: "


def _derive(material, info):
    return HKDF(algorithm=hashes.SHA256(), length=32, salt=None, info=DOMAIN + info).derive(material)


def derive_key(fleet_pem):
    """Offline recovery only. Return the hex archive key, never print it."""
    if isinstance(fleet_pem, str):
        fleet_pem = fleet_pem.encode()
    try:
        key = serialization.load_pem_private_key(fleet_pem, password=None)
    except (TypeError, ValueError, UnsupportedAlgorithm):
        raise ValueError("invalid fleet signing key") from None
    if not isinstance(key, ec.EllipticCurvePrivateKey) or not isinstance(key.curve, ec.SECP256R1):
        raise ValueError("expected a P-256 fleet signing key")
    scalar = key.private_numbers().private_value.to_bytes(32, "big")
    return _derive(scalar, b"X25519 recipient from P-256 fleet signer").hex()


def _raw(value):
    if not re.fullmatch(r"[a-fA-F0-9]{64}", value):
        raise ValueError("expected a 32-byte hex archive key")
    return bytes.fromhex(value)


def _private(value):
    return x25519.X25519PrivateKey.from_private_bytes(_raw(value))


def public_key(private_hex):
    return _private(private_hex).public_key().public_bytes_raw().hex()


def _recipient():
    return _raw(PUBLIC_FILE.read_text(encoding="ascii").strip())


def _metadata(kind, version, source):
    if kind not in KINDS or not re.fullmatch(r"[1-9][0-9]{0,9}", str(version)) or int(version) >= 2**32:
        raise ValueError("invalid archive kind or version")
    if not re.fullmatch(r"[0-9a-f]{40}", source):
        raise ValueError("expected a full lowercase source commit")
    return MAGIC, KINDS[kind], int(version), bytes.fromhex(source)


def _cipher(private, peer, recipient, header):
    shared = private.exchange(x25519.X25519PublicKey.from_public_bytes(peer))
    return AESGCM(_derive(shared, b"AES-256-GCM package" + recipient + header))


def encrypt(kind, version, source, data):
    metadata = _metadata(kind, version, source)
    recipient = _recipient()
    ephemeral = x25519.X25519PrivateKey.generate()
    nonce = os.urandom(12)
    header = HEADER.pack(*metadata, ephemeral.public_key().public_bytes_raw(), nonce)
    cipher = _cipher(ephemeral, recipient, recipient, header)
    return header + cipher.encrypt(nonce, data, header)


def decrypt(kind, version, source, data):
    metadata = _metadata(kind, version, source)
    if len(data) < HEADER.size + 16:
        raise ValueError("truncated archive envelope")
    header = data[:HEADER.size]
    fields = HEADER.unpack(header)
    if fields[:4] != metadata:
        raise ValueError("archive metadata mismatch")
    ephemeral, nonce = fields[4:]
    recipient = _recipient()
    private = _private(os.environ.get("VAULT_KEY", ""))
    if private.public_key().public_bytes_raw() != recipient:
        raise ValueError("archive key does not match the pinned recipient")
    try:
        cipher = _cipher(private, ephemeral, recipient, header)
        return cipher.decrypt(nonce, data[HEADER.size:], header)
    except (InvalidTag, ValueError):
        raise ValueError("archive authentication failed") from None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("encrypt", "decrypt"))
    parser.add_argument("kind", choices=KINDS)
    parser.add_argument("version")
    parser.add_argument("source")
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    operation = encrypt if args.action == "encrypt" else decrypt
    try:
        result = operation(args.kind, args.version, args.source, args.input.read_bytes())
        # Authenticate before creating output. Never overwrite a prior recovery.
        fd = os.open(args.output, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600)
        try:
            with os.fdopen(fd, "wb") as stream:
                stream.write(result)
        except BaseException:
            args.output.unlink(missing_ok=True)
            raise
    except (OSError, ValueError, OverflowError) as error:
        parser.exit(1, f"vault: {error}\n")


if __name__ == "__main__":
    main()
