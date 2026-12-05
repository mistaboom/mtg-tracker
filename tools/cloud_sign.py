#!/usr/bin/env python3
"""Check or seal a firmware archive against its reserved source commit.

Run from the reviewed controller checkout. Only the isolated builder compiles the
reserved source. The controller treats the entire archived source tree as data.
"""
import argparse
from contextlib import redirect_stderr, redirect_stdout
import gzip
import io
import json
import os
from pathlib import Path
import re
import tarfile
import tempfile

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec

import fw_release as fw
from fw_release import require
import release
import release_build as build

CHALLENGE = b"MTG Tracker private Actions signer readiness probe v1\n"
LIMIT = 128 << 20
INPUTS = {
    build.INPUTS, "release.json", "source.tar", "dependencies.lock", "sdkconfig",
    "fw_public.pem", build.installer.BUNDLE,
    *("build/" + name for name in build.BUILD_FILES),
    *("evidence/" + name for name in ("ctest.log", "host-build.log", "host-config.log",
                                      "image.log", "python.txt", "submodules.txt", "symbols.txt", "target.log")),
}
SIGNED = {build.SUMS, "factory-replay.log", "assets/tracker.bin", "assets/tracker.manifest"}


def signer(pem):
    # Never include parser diagnostics, secret text or signatures in runner logs.
    try:
        key = serialization.load_pem_private_key(pem.encode(), password=None)
    except (ValueError, TypeError, AttributeError):
        raise ValueError("missing or invalid fleet signing key") from None
    require(build.fingerprint() != build.factory.TRIAL_SHA256
            and isinstance(key, ec.EllipticCurvePrivateKey)
            and key.public_key().public_numbers() == fw.public_key().public_numbers(),
            "expected the pinned production signer")
    return key


def attest(key, message):
    signature = key.sign(message, ec.ECDSA(hashes.SHA256(), deterministic_signing=True))
    fw.public_key().verify(signature, message, ec.ECDSA(hashes.SHA256()))
    return signature


def probe(pem):
    attest(signer(pem), CHALLENGE)
    print("Verified signer readiness for public SPKI SHA-256", build.fingerprint())


def unpack(data, out, signed):
    # No executable files or module names are accepted in the unsigned input.
    # Keep the nested source.tar opaque throughout. Only authenticated
    # archives may contain site files, which build.verify reconstructs in full.
    require(len(data) <= LIMIT, "oversize archive")
    with gzip.GzipFile(fileobj=io.BytesIO(data)) as compressed:
        plain = compressed.read(LIMIT + 1)
    require(len(plain) <= LIMIT, "oversize expanded archive")
    expected = INPUTS | SIGNED if signed else INPUTS
    seen = set()
    with tarfile.open(fileobj=io.BytesIO(plain), mode="r:") as archive:
        for item in archive:
            name = item.name
            require(item.type == tarfile.REGTYPE and not item.sparse and 0 <= item.size <= LIMIT
                    and name not in seen and len(seen) < 64 and not item.pax_headers
                    and (name in expected or (signed and re.fullmatch(r"site/[a-zA-Z0-9_./-]+", name)
                                             and not {"", ".", ".."}.intersection(name.split("/")))),
                    "unexpected private archive entry")
            seen.add(name)
    require(expected <= seen, "incomplete private archive")
    release.unpack(data, out)


def check_source(source, out):
    # A recovery checkout can contain later commits, release tags and the vault.
    # Compare the same exact commit archive the isolated builder created.
    require(re.fullmatch("[0-9a-f]{40}", source)
            and release.git("cat-file", "-t", source) == b"commit\n", "expected a fetched commit")
    require(release.git("archive", "--format=tar", source) == (out / "source.tar").read_bytes(),
            "source snapshot differs from reviewed Git commit")
    # Compare inert bytes only. Require review in the controller when changing
    # the trust root, dependency lock or browser installer.
    pins = ("main/fw_public.pem", "dependencies.lock", "installer/index.html", "installer/install.js",
            "installer/style.css", "installer/serial.js", "installer/tracker.png", "installer/d8.png",
            "installer/notices.txt")
    for name in pins:
        trusted = fw.PUBLIC if name == "main/fw_public.pem" else fw.ROOT / name
        require(release.git("cat-file", "blob", f"{source}:{name}") == trusted.read_bytes(),
                f"reviewed source differs from controller pin for {name}")


def check_evidence(version, out):
    target = out / "build"
    desc = json.loads((target / "project_description.json").read_bytes())
    require(desc["project_name"] == fw.PROJECT.decode() and desc["project_version"] == str(version)
            and desc["target"] == "esp32s3" and desc["git_revision"] == "v5.5.5",
            "wrong IDF build description")
    # The S3 app descriptor starts at byte 32. Its IDF version and ELF digest
    # begin at offsets 112 and 144 within esp_app_desc_t.
    app = (target / "lvgl_demo_v9.bin").read_bytes()
    require(app[144:176].rstrip(b"\0") == b"v5.5.5"
            and app[176:208].hex() == build.sha((target / "lvgl_demo_v9.elf").read_bytes()),
            "firmware does not match archived IDF version and ELF")
    evidence = out / "evidence"
    symbols = {row.split()[-1] for row in (evidence / "symbols.txt").read_text().splitlines() if row.strip()}
    require(symbols == build.SYMBOLS, "missing linked feature evidence")
    require(re.search(r"^100% tests passed, 0 tests failed out of [1-9][0-9]*$",
                      (evidence / "ctest.log").read_text(), re.MULTILINE), "missing passing test evidence")


def check_archive(version, source, out, signed):
    check_source(source, out)
    check_evidence(version, out)
    if signed:
        build.verify(version, out, source=source)
    else:
        build.verify_inputs(version, out, source=source)


def write_once(path, data):
    if path.exists():
        require(not path.is_symlink() and path.read_bytes() == data, "conflicting output")
    else:
        with path.open("xb") as stream:
            stream.write(data)


def read_package(path, limit=LIMIT):
    with path.open("rb") as stream:
        data = stream.read(limit + 1)
    require(len(data) <= limit, "oversize package")
    return data


def check_unsigned(version, source, unsigned, out):
    unpack(read_package(unsigned), out, False)
    check_archive(version, source, out, False)


def validate(version, source, unsigned):
    with tempfile.TemporaryDirectory() as tmp:
        check_unsigned(version, source, unsigned, Path(tmp) / "archive")


def seal(version, source, unsigned, signed, pem):
    key = signer(pem)
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        out = root / "archive"
        check_unsigned(version, source, unsigned, out)
        # fw.sign takes a file. Keep it outside both trees on the hosted Linux
        # runner's memory filesystem and remove it before launching any replay.
        with tempfile.TemporaryDirectory(dir="/dev/shm") as ram:
            path = Path(ram) / "signer.pem"
            with path.open("xb") as stream:
                os.fchmod(stream.fileno(), 0o600)
                stream.write(pem.encode())
            fw.sign(out / "build", path, root / "assets", deterministic=True)
        build.finish(version, out, root, source=source)
        data = release.pack(out)
        sig = attest(key, release.record(version, source, data))
        # Frame the original DER signature and gzip bytes without changing
        # the signed record. This also accepts the previously sealed v12 pair.
        require(len(data) <= LIMIT, "oversize archive")
        write_once(signed, bytes([len(sig)]) + sig + data)


def verify(version, source, signed, out):
    package = read_package(signed, LIMIT + 73)
    # A P-256 DER signature is 8 to 72 bytes. Authenticate before decompression.
    require(package and 8 <= package[0] <= 72 and len(package) > 1 + package[0], "invalid signed package")
    split = 1 + package[0]
    data = package[split:]
    fw.public_key().verify(package[1:split], release.record(version, source, data),
                           ec.ECDSA(hashes.SHA256()))
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        fresh = Path(tmp) / "archive"
        unpack(data, fresh, True)
        check_archive(version, source, fresh, True)
        if out.exists():
            require(not out.is_symlink() and build.hashes(out) == build.hashes(fresh), "conflicting archive")
        else:
            fresh.rename(out)


def main():
    os.umask(0o077)
    # Remove the Actions secret before starting Git, replay, or any other child.
    pem = os.environ.pop("FLEET_SIGNER_PEM", None)
    os.environ.pop("VAULT_KEY", None)
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_subparsers(dest="action", required=True)
    actions.add_parser("probe")
    for name in ("validate", "seal", "verify"):
        cmd = actions.add_parser(name)
        cmd.add_argument("version", type=build.number)
        cmd.add_argument("source")
        if name in ("validate", "seal"):
            cmd.add_argument("unsigned", type=Path)
        if name in ("seal", "verify"):
            cmd.add_argument("signed", type=Path)
        if name == "verify":
            cmd.add_argument("out", type=Path)
    args = vars(parser.parse_args())
    action = args.pop("action")
    # Archive contents, parser errors and replay output must stay out of public
    # Actions logs. Only print a fixed result after the operation finishes.
    try:
        if action == "probe":
            probe(pem)
            return
        with open(os.devnull, "w") as sink, redirect_stdout(sink), redirect_stderr(sink):
            if action == "seal":
                seal(**args, pem=pem)
            else:
                {"validate": validate, "verify": verify}[action](**args)
    except Exception:
        raise SystemExit(f"Firmware {action} failed") from None
    print(f"Firmware {action} succeeded for v{args['version']} from {args['source']}")


if __name__ == "__main__":
    main()
