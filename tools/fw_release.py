#!/usr/bin/env python3
"""Offline tracker release assets. Use the ESP-IDF 5.5 Python environment."""
import argparse
import hashlib
import io
import json
import re
import struct
from pathlib import Path

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, utils
from esptool.bin_image import ESP32S3FirmwareImage

ROOT = Path(__file__).resolve().parents[1]
PUBLIC = ROOT / "main/fw_public.pem"
PROJECT = b"lvgl_demo_v9"
BOARD = b"ws-s3-216"
HEADER = struct.Struct("<4sII12s24s32s")
MANIFEST_SIZE = HEADER.size + 64
SLOT_SIZE = 4 << 20
IMAGE = "tracker.bin"
MANIFEST = "tracker.manifest"


def require(ok, message):
    if not ok:
        raise ValueError(message)


def public_key():
    key = serialization.load_pem_public_key(PUBLIC.read_bytes())
    require(isinstance(key, ec.EllipticCurvePublicKey) and isinstance(key.curve, ec.SECP256R1),
            "expected a P-256 public key")
    return key


def check_esp(data):
    image = ESP32S3FirmwareImage(io.BytesIO(data))
    require(image.chip_id == 9 and image.append_digest and
            image.data_length + 32 == len(data) and image.stored_digest == image.calc_digest and
            image.checksum == image.calculate_checksum(), "invalid S3 image, digest or exact length")


def header(data):
    require(288 <= len(data) <= SLOT_SIZE, "image outside slot bounds")
    check_esp(data)
    require(data[32:36] == bytes.fromhex("3254cdab") and data[80:112] == PROJECT.ljust(32, b"\0"),
            "wrong ESP app descriptor or project")
    version = data[48:80].rstrip(b"\0")
    require(re.fullmatch(rb"[1-9][0-9]{0,9}", version) and int(version) <= 0xffffffff,
            "build with -D PROJECT_VER=<positive decimal uint32>")
    require(PUBLIC.read_bytes() + b"\0" in data, "image does not embed this exact public PEM")
    return HEADER.pack(b"MTG1", int(version), len(data), BOARD, PROJECT, hashlib.sha256(data).digest())


def verify(data, manifest):
    signed = header(data)
    require(len(manifest) == MANIFEST_SIZE and manifest[:HEADER.size] == signed,
            "manifest does not match the image")
    r, s = (int.from_bytes(manifest[i:i + 32], "big") for i in (80, 112))
    try:
        public_key().verify(utils.encode_dss_signature(r, s), signed, ec.ECDSA(hashes.SHA256()))
    except InvalidSignature as exc:
        raise ValueError("bad release signature") from exc
    return HEADER.unpack(signed)[1]


def assets(folder):
    data, manifest = (folder / IMAGE).read_bytes(), (folder / MANIFEST).read_bytes()
    version = verify(data, manifest)
    print(f"Verified release {version}, {len(data)} bytes, {SLOT_SIZE - len(data)} free per slot, "
          f"{len(manifest)} detached signature manifest bytes, SHA-256 {hashlib.sha256(data).hexdigest()}")
    return data, manifest, version


def check_build(build):
    boot = json.loads((build / "bootloader/config/sdkconfig.json").read_text())
    require(boot["BOOTLOADER_APP_ROLLBACK_ENABLE"] and not boot["BOOTLOADER_APP_ANTI_ROLLBACK"],
            "expected IDF bootloader rollback with no eFuse version changes")
    cfg = json.loads((build / "config/sdkconfig.json").read_text())
    require(cfg["BOOTLOADER_APP_ROLLBACK_ENABLE"] and cfg["ESPTOOLPY_FLASHSIZE"] == "16MB"
            and cfg["IDF_TARGET"] == "esp32s3" and not cfg["SECURE_BOOT"]
            and not cfg.get("SECURE_FLASH_ENC_ENABLED"), "expected rollback-enabled 16 MiB S3 build")
    return boot, cfg


def sign(build, key_path, out, *, deterministic=False):
    check_build(build)
    require(not key_path.resolve().is_relative_to(ROOT), "keep signing keys outside the checkout")
    require(not key_path.stat().st_mode & 0o077, "restrict private key permissions to owner only")
    key = serialization.load_pem_private_key(key_path.read_bytes(), password=None)
    require(isinstance(key, ec.EllipticCurvePrivateKey) and
            key.public_key().public_numbers() == public_key().public_numbers(),
            "signing key does not match embedded trust root")
    data = (build / "lvgl_demo_v9.bin").read_bytes()
    signed = header(data)
    # Production recovery can resume from archived unsigned inputs with identical RFC 6979 bytes.
    algorithm = (ec.ECDSA(hashes.SHA256(), deterministic_signing=True) if deterministic
                 else ec.ECDSA(hashes.SHA256()))
    rs = utils.decode_dss_signature(key.sign(signed, algorithm))
    manifest = signed + b"".join(i.to_bytes(32, "big") for i in rs)
    verify(data, manifest)
    out.mkdir(parents=True, exist_ok=True)
    require(not (out / IMAGE).exists() and not (out / MANIFEST).exists(),
            "choose a fresh output directory for each release")
    for name, blob in ((IMAGE, data), (MANIFEST, manifest)):
        with (out / name).open("xb") as f:
            f.write(blob)
    assets(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    cmds = parser.add_subparsers(dest="cmd", required=True)
    make = cmds.add_parser("sign")
    for name in ("build", "key", "out"):
        make.add_argument("--" + name, type=Path, required=True)
    cmds.add_parser("verify").add_argument("--assets", type=Path, required=True)
    for name, help_text in (("factory", "create a destructive first-install package in a fresh directory"),
                            ("verify-factory", "check every factory file against the build and signed OTA pair")):
        cmd = cmds.add_parser(name, help=help_text)
        for option in ("build", "assets", "out"):
            cmd.add_argument("--" + option, type=Path, required=True)
        cmd.add_argument("--fixture", action="store_true",
                         help="mark or check a test-only package, allowing the local trial signer")
    args = parser.parse_args()
    if args.cmd == "sign":
        sign(args.build, args.key, args.out)
    elif args.cmd == "verify":
        assets(args.assets)
    else:
        from fw_factory import factory, verify_factory
        action = factory if args.cmd == "factory" else verify_factory
        action(args.build, args.assets, args.out, args.fixture)


if __name__ == "__main__":
    main()
