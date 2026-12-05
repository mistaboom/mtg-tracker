"""Shared Git and archive helpers. Preserve the original signature domain for recovery."""
import gzip
import io
import subprocess
import tarfile

import release_build as build
from fw_release import ROOT, require

DOMAIN = b"MTG private release archive v1\n"


def git(*args, data=None, env=None):
    return subprocess.check_output(["git", "--no-replace-objects", *args], cwd=ROOT, input=data, env=env,
                                   stderr=subprocess.PIPE)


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
    return gzip.compress(result.getvalue(), compresslevel=6, mtime=0)


def unpack(data, out):
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as tar:
        names = set()
        for entry in tar:
            require(entry.isfile() and entry.name not in names and not entry.name.startswith("/")
                    and not {"", ".", ".."}.intersection(entry.name.split("/")), "unsafe archive")
            names.add(entry.name)
        tar.extractall(out, filter="data")
