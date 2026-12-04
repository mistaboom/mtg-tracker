#!/usr/bin/env python3
"""Reserve, build once and seal a private archive. Only Actions publishes."""
import argparse
import fcntl
import io
import json
import os
from pathlib import Path
import re
import secrets
import subprocess
import sys
import tarfile
import tempfile
from urllib.error import HTTPError
from urllib.request import urlopen

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
import release_build as build
from fw_release import public_key, require, ROOT

REPO = "mistaboom/mtg-tracker-private"
PUBLIC = "https://github.com/mistaboom/mtg-tracker.git"
REMOTE = "git@github.com:" + REPO + ".git"
VAULT = "refs/heads/firmware-vault"
LOCAL = "refs/mtg/private-vault"
BASE = Path.home() / "Documents/MTG-private-releases"
KEY = Path.home() / ".local/share/mtg-tracker/production/signer.pem"
DOMAIN = b"MTG private release archive v1\n"


def git(*args, data=None, env=None):
    return subprocess.check_output(["git", *args], cwd=ROOT, input=data, env=env)


def oid(*args):
    return git(*args).decode().strip()


def sync():
    # Refuse to send even the reservation to a public destination. The SSH
    # connection below must independently succeed against the fixed private URL.
    try:
        with urlopen("https://api.github.com/repos/" + REPO, timeout=30):
            raise ValueError("private repository is anonymously visible")
    except HTTPError as exc:
        if exc.code != 404:
            raise
    refs = dict(line.split()[::-1] for line in oid("ls-remote", REMOTE, VAULT, "refs/heads/main").splitlines())
    require("refs/heads/main" in refs, "missing private main")
    git("fetch", "--no-tags", PUBLIC, "refs/heads/main")
    git("merge-base", "--is-ancestor", build.revision(), "FETCH_HEAD")
    if VAULT in refs:
        git("fetch", "--no-tags", REMOTE, VAULT + ":" + LOCAL)
        require(oid("rev-parse", LOCAL) == refs[VAULT], "vault advanced, retry")
    else:
        require(not oid("for-each-ref", "--format=%(refname)", LOCAL), "lost private vault")
    return refs.get(VAULT)


def append(parent, files, message, source=None):
    with tempfile.TemporaryDirectory() as tmp:
        env = dict(os.environ, GIT_INDEX_FILE=str(Path(tmp) / "index"))
        git("read-tree", parent or "--empty", env=env)
        for path, data in files.items():
            require(not git("ls-files", "--", path, env=env), "refusing archive replacement")
            blob = git("hash-object", "-w", "--stdin", data=data).decode().strip()
            git("update-index", "--add", "--cacheinfo", "100644", blob, path, env=env)
        tree = git("write-tree", env=env).decode().strip()
        commit = oid("commit-tree", tree, *(["-p", parent] if parent else []),
                     *(["-p", source] if source else []),
                     "-m", message)
    git("push", REMOTE, commit + ":" + VAULT)
    git("update-ref", LOCAL, commit, parent or "0" * 40)
    return commit


def record(version, source, data):
    return DOMAIN + f"{version}\n{source}\n{build.sha(data)}\n".encode()


def pack(out):
    result = io.BytesIO()
    # Normalize all tar metadata. Retries compare the entire archive, including evidence.
    with tarfile.open(fileobj=result, mode="w") as tar:
        for name, path in build.files(out).items():
            info = tarfile.TarInfo(name)
            info.mode = 0o600
            info.size = path.stat().st_size
            with path.open("rb") as stream:
                tar.addfile(info, stream)
    import gzip
    return gzip.compress(result.getvalue(), compresslevel=6, mtime=0)


def unpack(data, out):
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as tar:
        names = set()
        for entry in tar:
            require(entry.isfile() and entry.name not in names and not entry.name.startswith("/")
                    and not {"", ".", ".."}.intersection(entry.name.split("/")), "unsafe archive")
            names.add(entry.name)
        tar.extractall(out, filter="data")


def read(vault, n, name):
    return git("show", f"{vault}:{n}/{name}")


def restore(vault, n, out):
    reservation = json.loads(read(vault, n, "reservation.json"))
    source = reservation["source"]
    require(re.fullmatch("[a-f0-9]{40}", source) and reservation["version"] == n, "wrong reservation")
    data = read(vault, n, "archive.tar.gz")
    public_key().verify(read(vault, n, "archive.sig"), record(n, source, data), ec.ECDSA(hashes.SHA256()))
    git("merge-base", "--is-ancestor", source, vault)
    print(f"Authenticated v{n} source {source}, private archive SHA-256 {build.sha(data)}", flush=True)
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        work = Path(tmp)
        fresh = work / "archive"
        unpack(data, fresh)
        if out.exists():
            require(build.hashes(out) == build.hashes(fresh),
                    "local archive differs from sealed bytes")
        src = work / "reviewed"
        git("worktree", "add", "--detach", str(src), source)
        try:
            require((src / "main/fw_public.pem").read_bytes() == (ROOT / "main/fw_public.pem").read_bytes(),
                    "different fleet key")
            subprocess.run([sys.executable, "-B", "tools/release_build.py", "verify", str(n), fresh],
                           cwd=src, check=True)
        finally:
            git("worktree", "remove", str(src))
        if not out.exists():
            fresh.rename(out)


def reserve(n, source, existing):
    require(n > max(existing, default=7), "number must exceed every reserved or retired version")
    return (json.dumps(dict(version=n, source=source, nonce=secrets.token_hex(16)), sort_keys=True) + "\n").encode()


def prepare(n, reviewed):
    require(build.revision() == reviewed, "supply the full reviewed HEAD of a clean checkout")
    vault = sync()
    existing = {int(x) for x in oid("ls-tree", "--name-only", vault).splitlines()} if vault else set()
    out = BASE / str(n)
    receipt = BASE / f"{n}.reservation"
    if n in existing:
        entries = set(oid("ls-tree", "--name-only", f"{vault}:{n}").splitlines())
        require(json.loads(read(vault, n, "reservation.json"))["source"] == reviewed,
                "this number belongs to a different reviewed revision")
        if "archive.sig" in entries:
            restore(vault, n, out)
            return
        require(entries == {"reservation.json"} and read(vault, n, "reservation.json") == receipt.read_bytes()
                and json.loads(receipt.read_bytes())["source"] == reviewed, "foreign or conflicting reservation")
        require(n == max(existing), "unfinished older number is retired")
    else:
        require(not out.exists(), "unregistered output exists")
        ticket = reserve(n, reviewed, existing)
        if receipt.exists():
            # The first push may have failed before the remote accepted it.
            ticket = receipt.read_bytes()
            old = json.loads(ticket)
            require(old["version"] == n and old["source"] == reviewed
                    and not (BASE / f"{n}.started").exists(), "conflicting local reservation")
        else:
            with receipt.open("xb") as f:
                f.write(ticket)
        vault = append(vault, {f"{n}/reservation.json": ticket}, f"Reserve firmware {n} at {reviewed}", source=reviewed)
    if not out.exists():
        # A lost or partial build cannot silently yield a second image.
        with (BASE / f"{n}.started").open("xb") as f:
            f.write(receipt.read_bytes())
        build.build(n, out)
    build.sign(n, out, KEY)
    data = pack(out)
    key = serialization.load_pem_private_key(KEY.read_bytes(), password=None)
    signature = key.sign(record(n, reviewed, data), ec.ECDSA(hashes.SHA256(), deterministic_signing=True))
    public_key().verify(signature, record(n, reviewed, data), ec.ECDSA(hashes.SHA256()))
    require(sync() == vault, "vault advanced, retry without rebuilding")
    vault = append(vault, {f"{n}/archive.tar.gz": data, f"{n}/archive.sig": signature},
                   f"Seal firmware {n} from {reviewed} ({build.sha(data)})")
    restore(vault, n, out)


def gate(n, channel, evidence):
    require(channel in ("verify", "validation", "stable"), "unknown operation")
    if channel == "validation":
        require(n == 8, "only the baseline is a validation prerelease")
    if channel == "stable":
        require(n >= 9, "baseline must remain validation only")
        require(re.fullmatch(r"BOARD-ONLINE [A-Za-z0-9._/-]{3,160}", evidence),
                "record association, DHCP and validated GitHub HTTPS on L privately, then supply BOARD-ONLINE and its evidence reference")


def main():
    os.umask(0o077)
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest="cmd", required=True)
    for cmd in ("prepare", "release", "restore"):
        a = sub.add_parser(cmd)
        a.add_argument("version", type=build.number)
        if cmd != "restore":
            a.add_argument("reviewed_sha")
        if cmd == "release":
            a.add_argument("channel", choices=("validation", "stable"))
            a.add_argument("--evidence", default="")
        if cmd == "restore":
            a.add_argument("out", type=Path)
    args = p.parse_args()
    n = args.version
    if args.cmd == "restore":
        gate(n, os.environ["CHANNEL"], os.environ.get("BOARD_EVIDENCE", ""))
        restore("refs/remotes/origin/firmware-vault", n, args.out.resolve())
        return
    if args.cmd == "release":
        gate(n, args.channel, args.evidence)
    BASE.mkdir(mode=0o700, parents=True, exist_ok=True)
    with (BASE / ".lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        prepare(n, args.reviewed_sha)
    if args.cmd == "release":
        subprocess.run(["gh", "workflow", "run", "release.yml", "-R", REPO, "--ref", "main",
                        "-f", f"version={n}", "-f", f"channel={args.channel}",
                        "-f", f"board_evidence={args.evidence}"], check=True)


if __name__ == "__main__":
    main()
