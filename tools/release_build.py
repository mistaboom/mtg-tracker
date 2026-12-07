#!/usr/bin/env python3
"""Build from a reviewed Git revision, then sign and verify its private archive offline.

The coordinator reserves numbers and stores these directories durably. Never serve an
archive as a site. Only vetted files from assets/ and site/ are distribution inputs.
"""
import argparse
import io
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
from urllib.request import urlopen

import esptool
from cryptography.hazmat.primitives import serialization

import build_installer as installer
import fw_factory as factory
import fw_release as fw
from fw_factory import sha
from fw_release import ROOT, require

IDF = "b774170ff46c393eeb5e495ea37936038d3f4f4f"  # Espressif v5.5.5
GCC = "xtensa-esp-elf-gcc (crosstool-NG esp-14.2.0_20260121) 14.2.0"
BUILD_FILES = (*factory.IDF_FILES.values(), "config/sdkconfig.json", "bootloader/config/sdkconfig.json",
               "flasher_args.json", "project_description.json", "lvgl_demo_v9.elf", "lvgl_demo_v9.map",
               "bootloader/bootloader.elf", "bootloader/bootloader.map")
SYMBOLS = {"esp_wifi_connect", "wifi_sync_tick", "fw_http_fetch", "fw_online_tick", "fw_peer_tick",
           "fw_tls_esp", "esp_crt_bundle_attach", "fw_offer", "fw_feed", "fw_boot"}
INPUTS = "INPUTS.sha256"
SUMS = "SHA256SUMS"


def number(value):
    require(re.fullmatch(r"[1-9][0-9]{0,9}", value) and int(value) <= 0xffffffff,
            "version must be a canonical positive uint32")
    return int(value)


def output(*args, cwd=ROOT):
    return subprocess.check_output(args, cwd=cwd, text=True).strip()


def revision():
    require(not output("git", "status", "--porcelain", "--untracked-files=normal"),
            "use an isolated clean checkout of the reviewed revision")
    return output("git", "rev-parse", "HEAD")


def fingerprint():
    public = fw.public_key()
    spki = serialization.PublicFormat.SubjectPublicKeyInfo
    require(fw.PUBLIC.read_bytes() == public.public_bytes(serialization.Encoding.PEM, spki),
            "embed only one canonical P-256 public key")
    return sha(public.public_bytes(serialization.Encoding.DER, spki))


def identity(version, *, source=None):
    key = fingerprint()
    require(key != factory.TRIAL_SHA256, "refusing trial signing identity")
    return dict(version=version, source=revision() if source is None else source, fingerprint=key, idf=IDF, compiler=GCC,
                esptool="4.14.0", lock_sha256=sha((ROOT / "dependencies.lock").read_bytes()))


def files(folder):
    result = {}
    for path in sorted(folder.rglob("*")):
        require(not path.is_symlink() and (path.is_file() or path.is_dir()), "unsafe archive entry")
        if path.is_file():
            name = path.relative_to(folder).as_posix()
            require("\n" not in name and "\\" not in name, "unsafe archive filename")
            result[name] = path
    return result


def hashes(folder):
    return {name: sha(path.read_bytes()) for name, path in files(folder).items()}


def sums(folder, inputs=False):
    lines = []
    for name, digest in hashes(folder).items():
        if name == SUMS:
            continue
        if inputs and (name in {INPUTS, "factory-replay.log"} or name.startswith(("assets/", "site/"))):
            continue
        lines.append(f"{digest}  {name}\n")
    return "".join(lines).encode()


def bundle():
    if os.getenv("MTG_JS_BUNDLE"):
        data = Path(os.environ["MTG_JS_BUNDLE"]).read_bytes()
    else:
        url = "https://registry.npmjs.org/esptool-js/-/esptool-js-0.7.1.tgz"
        with urlopen(url, timeout=60) as remote:
            package = remote.read(8 << 20)
        with tarfile.open(fileobj=io.BytesIO(package), mode="r:gz") as archive:
            data = archive.extractfile("package/bundle.js").read(1 << 20)
    require(sha(data) == installer.BUNDLE_SHA256, "wrong esptool-js bundle")
    return data


def log(path, *args, cwd=ROOT):
    print("+", *args, flush=True)
    with path.open("xb") as stream:
        result = subprocess.run(args, cwd=cwd, stdout=stream, stderr=subprocess.STDOUT)
    if result.returncode:
        print(path.read_text(errors="replace")[-4000:], file=sys.stderr)
        result.check_returncode()


def toolchain(evidence):
    idf = Path(os.environ["IDF_PATH"]).resolve()
    require(Path(shutil.which("idf.py")).resolve() == idf / "tools/idf.py"
            and output("git", "rev-parse", "HEAD", cwd=idf) == IDF
            and output("idf.py", "--version") == "ESP-IDF v5.5.5"
            and not output("git", "status", "--porcelain", "--untracked-files=no", cwd=idf),
            "activate a clean, pinned ESP-IDF v5.5.5 checkout")
    subs = subprocess.check_output(["git", "submodule", "status", "--recursive"], cwd=idf, text=True)
    require(subs and all(line.startswith(" ") for line in subs.splitlines()),
            "initialize the exact IDF submodules")
    (evidence / "submodules.txt").write_text(subs)
    require(output("xtensa-esp32s3-elf-gcc", "--version").splitlines()[0] == GCC
            and esptool.__version__ == "4.14.0", "wrong Xtensa compiler or esptool")
    # Package names and versions only. Direct install URLs can include private credentials.
    from importlib.metadata import distributions
    packages = sorted(f"{d.name}=={d.version}" for d in distributions())
    (evidence / "python.txt").write_text(sys.version + "\n" + "\n".join(packages) + "\n")


def components(src):
    import yaml
    from idf_component_tools.hash_tools.validate import validate_hash_eq_hashdir

    lock = (src / "dependencies.lock").read_bytes()
    require(lock == (ROOT / "dependencies.lock").read_bytes(), "IDF changed the reviewed lock")
    deps = yaml.safe_load(lock)["dependencies"]
    require(deps.pop("idf")["version"] == "5.5.5", "unexpected IDF lock")
    managed = src / "managed_components"
    require({p.name for p in managed.iterdir() if p.is_dir()} ==
            {name.replace("/", "__") for name in deps}, "unexpected dependency set")
    for name, dep in deps.items():
        validate_hash_eq_hashdir(str(managed / name.replace("/", "__")), dep["component_hash"])


def check_image(version, build):
    _, cfg = fw.check_build(build)
    for feature in ("ESP_COREDUMP_ENABLE_TO_NONE", "MBEDTLS_HAVE_TIME_DATE",
                    "MBEDTLS_CERTIFICATE_BUNDLE", "MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_FULL"):
        require(cfg[feature], f"missing {feature}")
    factory.flash_plan(build)
    data = (build / factory.IDF_FILES["app"]).read_bytes()
    require(fw.HEADER.unpack(fw.header(data))[1] == version, "wrong embedded version")
    require(b"/mistaboom/mtg-tracker/releases/latest" in data, "missing GitHub downloader")


def build(version, out, test_only=False):
    # Fail closed on interrupted builds. The coordinator must recover a persisted
    # checkpoint or retire the number, never replace it with a different build.
    require(not out.exists(), "build output already reserved")
    info = None if test_only else identity(version)
    source = revision()
    out.mkdir(mode=0o700, parents=True)
    evidence = out / "evidence"
    evidence.mkdir()
    toolchain(evidence)
    if not test_only:
        (out / installer.BUNDLE).write_bytes(bundle())
    archive = out / "source.tar"
    subprocess.run(["git", "archive", "--format=tar", f"--output={archive}", source], cwd=ROOT, check=True)
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        src, target, host = work / "src", work / "target", work / "host"
        # Ignore every local sdkconfig, output directory and untracked file.
        with tarfile.open(archive) as snapshot:
            snapshot.extractall(src, filter="data")
        log(evidence / "target.log", "idf.py", "-B", target, "-D", "IDF_TARGET=esp32s3",
            "-D", f"PROJECT_VER={version}", "-D", f"MTG_RELEASE_BUILD={'OFF' if test_only else 'ON'}",
            "-D", f"SDKCONFIG={out / 'sdkconfig'}",
            "build", "size", cwd=src)
        components(src)
        check_image(version, target)
        symbols = output("xtensa-esp32s3-elf-nm", "-S", target / "lvgl_demo_v9.elf").splitlines()
        linked = {row.split()[-1]: row for row in symbols if row.split() and row.split()[-1] in SYMBOLS}
        require(linked.keys() == SYMBOLS, f"missing linked features {SYMBOLS - linked.keys()}")
        (evidence / "symbols.txt").write_text("\n".join(linked.values()) + "\n")
        log(evidence / "image.log", sys.executable, "-m", "esptool", "--chip", "esp32s3",
            "image_info", target / "lvgl_demo_v9.bin")
        for name in BUILD_FILES:
            dest = out / "build" / name
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(target / name, dest)
        for name in ("dependencies.lock", "main/fw_public.pem"):
            shutil.copyfile(src / name, out / Path(name).name)
        log(evidence / "host-config.log", "cmake", "-S", "tests/host", "-B", host, "-G", "Ninja",
            "-DCMAKE_BUILD_TYPE=Release", cwd=src)
        log(evidence / "host-build.log", "cmake", "--build", host, "-j4", cwd=src)
        log(evidence / "ctest.log", "ctest", "--test-dir", host, "-j3", "--no-tests=error",
            "--output-on-failure", cwd=src)
    require(revision() == source, "checkout changed during build")
    if not test_only:
        require(info == identity(version), "release identity changed during build")
        (out / "release.json").write_text(json.dumps(info, indent=2) + "\n")
        (out / INPUTS).write_bytes(sums(out, inputs=True))
        verify_inputs(version, out)


def verify_inputs(version, out, *, source=None):
    require((out / INPUTS).read_bytes() == sums(out, inputs=True), "private build inputs changed")
    require(json.loads((out / "release.json").read_bytes()) == identity(version, source=source),
            "wrong source, version, trust root or toolchain")
    require((out / "fw_public.pem").read_bytes() == fw.PUBLIC.read_bytes()
            and (out / "dependencies.lock").read_bytes() == (ROOT / "dependencies.lock").read_bytes()
            and sha((out / installer.BUNDLE).read_bytes()) == installer.BUNDLE_SHA256,
            "unexpected archived key, lock or browser driver")
    check_image(version, out / "build")


def stage(out, assets, site):
    site.mkdir()
    installer.stage(site, "pages", out / "build", assets, out / installer.BUNDLE)


def verify(version, out, *, source=None):
    verify_inputs(version, out, source=source)
    require((out / SUMS).read_bytes() == sums(out), "private archive changed")
    assets = out / "assets"
    require(set(files(assets)) == {fw.IMAGE, fw.MANIFEST}, "unexpected OTA files")
    require(fw.assets(assets)[2] == version, "wrong OTA release")
    require((out / "factory-replay.log").is_file(), "missing factory replay")
    # Reconstruct the browser plan, its digest and every UI/flash file independently
    # from the reviewed checkout and signed archive. Never publish regenerated output.
    with tempfile.TemporaryDirectory() as tmp:
        expected = Path(tmp) / "site"
        stage(out, assets, expected)
        require(hashes(expected) == hashes(out / "site"), "installer differs from reviewed inputs")
    print(f"Verified private archive v{version} at {out}")


def sign(version, out, key):
    if (out / SUMS).exists():
        return verify(version, out)
    verify_inputs(version, out)
    require(not key.resolve().is_relative_to(out), "keep key outside archive")
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        work = Path(tmp)
        assets = work / "assets"
        if (out / "assets").exists():
            # A completed signature survives a packaging interruption.
            require(set(files(out / "assets")) == {fw.IMAGE, fw.MANIFEST}
                    and fw.assets(out / "assets")[2] == version, "conflicting archived signature")
            shutil.copytree(out / "assets", assets)
        else:
            fw.sign(out / "build", key, assets, deterministic=True)
        finish(version, out, work)


def finish(version, out, work, *, source=None):
    """Package a verified pair in work/assets after the signer has discarded its key file."""
    assets, site = work / "assets", work / "site"
    stage(out, assets, site)
    log(work / "factory-replay.log", sys.executable, "-B", "tests/host/check_factory.py",
        "--build", out / "build", "--assets", assets, "--out", site / "releases" / str(version))
    # Install only complete outputs. A retry verifies every existing byte.
    replay = work / "factory-replay.log"
    # esptool prints random temporary paths. Retain only stable evidence so an
    # interrupted checkpoint can be compared byte for byte on another runner.
    proof = [line for line in replay.read_text().splitlines()
             if "all 16 MiB matched" in line or line.startswith("All 16 MiB match esptool")]
    require(len(proof) == 4, "incomplete factory replay")
    replay.write_text("\n".join(proof) + "\n")
    for name in ("assets", "site", "factory-replay.log"):
        src, dest = work / name, out / name
        if dest.exists():
            same = hashes(src) == hashes(dest) if src.is_dir() else src.read_bytes() == dest.read_bytes()
            require(same, f"conflicting {name}")
        else:
            src.rename(dest)
    (work / SUMS).write_bytes(sums(out))
    (work / SUMS).rename(out / SUMS)
    verify(version, out, source=source)


def main():
    os.umask(0o077)
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    for action in ("test", "build", "verify-inputs", "sign", "verify"):
        cmd = commands.add_parser(action)
        if action != "test":
            cmd.add_argument("version", type=number)
        cmd.add_argument("out", type=Path)
        if action == "sign":
            cmd.add_argument("key", type=Path)
    args = parser.parse_args()
    out = args.out.resolve()
    require(not out.is_relative_to(ROOT), "keep private archives outside the checkout")
    if args.action == "test":
        build(1, out, test_only=True)
    elif args.action == "sign":
        sign(args.version, out, args.key)
    else:
        {"build": build, "verify-inputs": verify_inputs, "verify": verify}[args.action](args.version, out)


if __name__ == "__main__":
    main()
