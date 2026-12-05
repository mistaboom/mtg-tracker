"""Generate independent signed fixtures. The throwaway private keys never leave memory."""
import hashlib
import json
import struct
import sys
from pathlib import Path

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, utils


def image(version):
    # Match test_fw.c's fake flash descriptor and byte generator.
    data = bytearray((index * 37 + version) % 256 for index in range(8195))
    data[48:112] = struct.pack("<32s32s", str(version).encode(), b"lvgl_demo_v9")
    return bytes(data)


key = ec.generate_private_key(ec.SECP256R1())
public = key.public_key().public_bytes(
    serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo
)


assets = Path(sys.argv[1]).parent / "https_assets"
assets.mkdir(exist_ok=True)


def manifest(name, version=2, board=b"ws-s3-216", project=b"lvgl_demo_v9",
             payload=None, signer=key):
    data = image(version) if payload is None else payload
    body = struct.pack("<4sII12s24s32s", b"MTG1", version, len(data), board, project,
                       hashlib.sha256(data).digest())
    r, s = utils.decode_dss_signature(signer.sign(body, ec.ECDSA(hashes.SHA256())))
    wire = body + r.to_bytes(32, "big") + s.to_bytes(32, "big")
    assert len(wire) == 144
    if name in ("v1", "v2", "wrong_board", "wrong_descriptor"):
        (assets / (name + ".manifest")).write_bytes(wire)
    if name in ("v1", "v2"):
        (assets / (name + ".bin")).write_bytes(data)
    return "static const fw_manifest_t " + name + " = {{" + ",".join(map(str, wire)) + "}};"


Path(sys.argv[1]).write_text("\n".join([
    "#ifdef FW_REAL_ASSETS",
    "const char fw_public_pem[] = " + json.dumps(Path(sys.argv[2]).read_text()) + ";",
    "#else",
    "const char fw_public_pem[] = " + json.dumps(public.decode()) + ";",
    manifest("v1", 1), manifest("v2"), manifest("v2_resigned"), manifest("v3", 3),
    manifest("wrong_board", board=b"other"),
    manifest("wrong_project", project=b"other"),
    manifest("wrong_key", signer=ec.generate_private_key(ec.SECP256R1())),
    manifest("wrong_descriptor", payload=image(1)),
    manifest("trailing", payload=image(2) + b"x"),
    "#endif", "",
]))
