#!/usr/bin/env python3
"""Reserve firmware numbers and retain opaque encrypted checkpoints on firmware-vault.

Use a full checkout of the dispatch commit and GH_TOKEN for GitHub API reads.
A new dispatch can recover the
original run's artifact, the stored checkpoint or the sealed release. Only a new
reservation may build. Callers authenticate decrypted contents before use.
"""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
from urllib.error import HTTPError
from urllib.request import Request, urlopen

from release_publish import HTTP, PAGES, REPO, blob, stable_pointer

ROOT = Path(__file__).resolve().parents[1]
API = "https://api.github.com/repos/" + REPO
VAULT = "refs/heads/firmware-vault"
LOCAL = "refs/remotes/origin/firmware-vault"
BASE = 12
BASE_SOURCE = "8f9af708d85baa739eb3e0ba8025523a831ca1cb"
TICKET, UNSIGNED, ARCHIVE, RETIRED = "reservation.json", "unsigned.enc", "archive.enc", "retired.json"
MAGIC = b"MTGVAULT1"
LIMIT = 95 << 20


def require(ok, why):
    if not ok:
        raise ValueError(why)


def number(value):
    require(re.fullmatch(r"[1-9][0-9]{0,9}", value) and int(value) <= 0xffffffff,
            "expected a positive decimal uint32 firmware number")
    return int(value)


def sha(value):
    require(isinstance(value, str) and re.fullmatch("[0-9a-f]{40}", value), "invalid source SHA")
    return value


def run_number(value):
    require(isinstance(value, str) and re.fullmatch("[1-9][0-9]{0,19}", value), "invalid run ID")
    return value


def git(*args, data=None, env=None):
    # Checkout supplies credentials for permitted pushes. The REST token stays
    # in this process and only goes to the fixed, non-redirecting API endpoint.
    child = dict(os.environ if env is None else env)
    child.pop("GH_TOKEN", None)
    return subprocess.check_output(["git", *args], cwd=ROOT, input=data, env=child)


def oid(*args):
    return git(*args).decode().strip()


def encode(**fields):
    return (json.dumps(fields, sort_keys=True) + "\n").encode()


def public(path):
    token = os.environ.get("GH_TOKEN")
    require(token and not re.search(r"\s", token), "supply the workflow token as GH_TOKEN for ledger API reads")
    require(not path or path.startswith("/"), "unexpected API path")
    req = Request(API + path, headers={"Accept": "application/vnd.github+json",
                                       "X-GitHub-Api-Version": "2022-11-28"})
    req.add_unredirected_header("Authorization", "Bearer " + token)
    # release_publish.HTTP refuses redirects. Let HTTPError reach unpublished()
    # so that only an actual 404 can count as an unused public number.
    with HTTP.open(req, timeout=45) as response:
        require(response.status == 200 and response.url == req.full_url, "unexpected repository response")
        return json.load(response)


def dispatch(env):
    expected = dict(GITHUB_REPOSITORY="mistaboom/mtg-tracker", GITHUB_REPOSITORY_ID="1482924318",
                    GITHUB_REF="refs/heads/main", GITHUB_EVENT_NAME="workflow_dispatch",
                    GITHUB_ACTOR="mistaboom", GITHUB_TRIGGERING_ACTOR="mistaboom", GITHUB_RUN_ATTEMPT="1")
    require(all(env.get(k) == v for k, v in expected.items()), "start a fresh owner dispatch on public main")
    allowed = {"https://github.com/" + REPO + suffix for suffix in ("", ".git")}
    require(oid("remote", "get-url", "--all", "origin") in allowed
            and oid("remote", "get-url", "--push", "--all", "origin") in allowed, "unexpected origin")
    repo = public("")
    require(repo["id"] == 1482924318 and repo["full_name"] == expected["GITHUB_REPOSITORY"]
            and repo["visibility"] == "public" and repo["default_branch"] == "main",
            "expected the public firmware repository")
    source = sha(env["GITHUB_SHA"])
    require(oid("rev-parse", "HEAD") == source, "checkout must match the dispatch commit")
    return source, run_number(env["GITHUB_RUN_ID"])


def append(parent, files, message):
    # Build a single-parent child in a separate index. Never merge source history
    # into the ledger. A competing push must lose before any build is authorized.
    bot = "github-actions[bot]"
    email = "41898282+github-actions[bot]@users.noreply.github.com"
    with tempfile.TemporaryDirectory() as tmp:
        env = dict(os.environ, GIT_INDEX_FILE=str(Path(tmp) / "index"),
                   GIT_AUTHOR_NAME=bot, GIT_AUTHOR_EMAIL=email,
                   GIT_COMMITTER_NAME=bot, GIT_COMMITTER_EMAIL=email)
        git("read-tree", parent, env=env)
        for path, data in files.items():
            require(not git("ls-files", "--", path, env=env), "refusing to replace a ledger entry")
            obj = git("hash-object", "-w", "--stdin", data=data).decode().strip()
            git("update-index", "--add", "--cacheinfo", "100644", obj, path, env=env)
        tree = git("write-tree", env=env).decode().strip()
        commit = git("commit-tree", tree, "-p", parent, "-m", message, env=env).decode().strip()
    git("-c", "http.followRedirects=false", "push", "--quiet", "--no-follow-tags", "origin", commit + ":" + VAULT)
    # Some checkout configurations do not update remote-tracking refs on push.
    if oid("rev-parse", LOCAL) == parent:
        git("update-ref", LOCAL, commit, parent)
    require(oid("rev-parse", LOCAL) == commit, "ledger changed during append")


def read(tip, n, name):
    path = f"{tip}:{n}/{name}"
    size = int(oid("cat-file", "-s", path))
    encrypted = name in (UNSIGNED, ARCHIVE)
    require(0 < size <= (LIMIT if encrypted else 1024), "unexpected ledger file size")
    data = git("cat-file", "blob", path)
    return ciphertext(data) if encrypted else json.loads(data)


def ciphertext(data):
    require(len(MAGIC) < len(data) <= LIMIT and data.startswith(MAGIC),
            "expected a bounded encrypted MTGVAULT1 package")
    return data


def ledger():
    tip = sha(oid("rev-parse", LOCAL))
    require(not oid("rev-list", "--merges", "-1", tip), "expected a separate linear ledger")
    # Every prior path must still have its original bytes. This also rejects
    # accidentally starting the ledger from a normal source checkout.
    changes = oid("log", "--format=", "--name-status", "--no-renames", tip)
    require(all(line.startswith("A\t") for line in changes.splitlines()), "ledger history is not append-only")
    rows = {}
    for line in oid("ls-tree", "-r", tip).splitlines():
        meta, path = line.split("\t")
        require(meta.startswith("100644 blob "), "unexpected ledger mode")
        directory, name = path.split("/", 1)
        rows.setdefault(number(directory), set()).add(name)
    require(rows and min(rows) == BASE and len(rows) == max(rows) - BASE + 1, "gap in firmware numbers")
    entries = {}
    for n, names in rows.items():
        ticket = read(tip, n, TICKET)
        if n == BASE:
            require(ticket == dict(version=BASE, source=BASE_SOURCE, purpose="published")
                    and names in ({TICKET}, {TICKET, ARCHIVE}), "unexpected initial release")
        else:
            require(set(ticket) == {"version", "source", "purpose", "run_id"}
                    and ticket["version"] == n and ticket["purpose"] == "publish", "invalid reservation")
            run_number(ticket["run_id"])
            if RETIRED in names:
                require(n < max(rows) and names == {TICKET, RETIRED}, "unexpected retirement")
            elif ARCHIVE in names:
                require(names == {TICKET, UNSIGNED, ARCHIVE}, "missing checkpoint or unknown entry")
            else:
                require(n == max(rows) and names in ({TICKET}, {TICKET, UNSIGNED}), "unfinished older entry")
        source = sha(ticket["source"])
        require(oid("cat-file", "-t", source) == "commit", "expected a source commit")
        git("merge-base", "--is-ancestor", source, "HEAD")
        entries[n] = ticket, names
    return tip, entries


def stable(entries):
    release = public("/releases/latest")
    tag = release["tag_name"]
    require(tag.startswith("v"), "unexpected Latest tag")
    n = number(tag[1:])
    require(n in entries, "Latest is outside the ledger")
    ticket, names = entries[n]
    ref = public("/git/ref/tags/" + tag)["object"]
    require((n == BASE or ARCHIVE in names) and RETIRED not in names
            and release.get("immutable") is True and not release["draft"] and not release["prerelease"]
            and ref["type"] == "commit" and ref["sha"] == ticket["source"],
            "expected an immutable stable release of the reserved source")
    require(not any(n < i < max(entries) and RETIRED not in names for i, (_, names) in entries.items()),
            "Latest moved behind an earlier publication")
    return n


def promoted(n):
    expected = stable_pointer(n)
    item = public("/contents/install/index.html?ref=gh-pages")
    require(item.get("sha") == blob(expected), f"finish the v{n} installer promotion first")
    url = PAGES + "install/"
    with urlopen(url, timeout=45) as response:
        require(response.url == url and response.read(len(expected) + 1) == expected,
                f"wait for the verified v{n} installer to deploy")


def unpublished(n):
    for path in (f"/git/ref/tags/v{n}", f"/releases/tags/v{n}",
                 f"/contents/versions/{n}?ref=gh-pages", f"/contents/validation/{n}?ref=gh-pages"):
        try:
            public(path)
        except HTTPError as exc:
            if exc.code == 404:
                continue
            raise
        raise ValueError(f"v{n} already has a public tag, release or staged installer")


def plan(env):
    source, run = dispatch(env)
    require(public("/git/ref/heads/main")["object"]["sha"] == source, "main advanced, dispatch again")
    mode = env.get("MODE") or "publish"
    version = number(env["VERSION"]) if env.get("VERSION") else None
    retire = number(env["RETIRE_VERSION"]) if env.get("RETIRE_VERSION") else None
    require(mode in ("publish", "verify", "rehearse")
            and not (mode == "rehearse" and version)
            and not (retire and (version or mode != "publish")), "invalid mode or recovery inputs")
    tip, entries = ledger()
    high = max(entries)
    ticket, names = entries[high]
    result = dict(version=1, source=source, run_id=run, build=False, seal=False, checkpoint=False, publish=False)
    if mode == "verify":
        n = version or max((i for i, (_, files) in entries.items() if ARCHIVE in files), default=None)
        require(n in entries and ARCHIVE in entries[n][1], "select a sealed release")
        ticket, names = entries[n]
        return dict(result, version=n, source=ticket["source"], run_id=ticket.get("run_id", run),
                    checkpoint=UNSIGNED in names)

    latest = stable(entries)
    if mode == "rehearse":
        promoted(latest)
        return dict(result, build=True)
    if not retire and (version or ticket["source"] == source):
        require(high > BASE and version in (None, high), "retry only the newest reservation after v12")
        # This includes interrupted pointer promotion. Reuse the signed bytes
        # even if main has advanced since the original dispatch.
        return dict(result, version=high, source=ticket["source"], run_id=ticket["run_id"],
                    checkpoint=UNSIGNED in names, seal=ARCHIVE not in names, publish=True)

    changes = {}
    if retire:
        require(retire == high and high > BASE and names == {TICKET},
                "retire only the newest lost build without a checkpoint")
        unpublished(high)
        changes[f"{high}/{RETIRED}"] = encode(version=high, run_id=run)
    else:
        require(latest == high, f"finish v{high} with version={high} before advancing")
    promoted(latest)
    n = number(str(high + 1))
    unpublished(n)
    changes[f"{n}/{TICKET}"] = encode(version=n, source=source, run_id=run, purpose="publish")
    append(tip, changes, f"Reserve firmware {n} at {source} in run {run}")
    return dict(result, version=n, build=True, seal=True, publish=True)


def transfer(action, n, source, path):
    dispatch(os.environ)
    tip, entries = ledger()
    require(n in entries, "unknown reservation")
    ticket, names = entries[n]
    require(ticket["source"] == source and RETIRED not in names, "wrong source or retired version")
    name = UNSIGNED if action in ("checkpoint", "inputs") else ARCHIVE
    if action in ("inputs", "download"):
        require(name in names, "missing encrypted package")
        data = read(tip, n, name)
        if path.exists():
            require(path.is_file() and not path.is_symlink() and path.read_bytes() == data, "conflicting output")
        else:
            with path.open("xb") as stream:
                stream.write(data)
        return
    require(action in ("checkpoint", "store") and n > BASE and n == max(entries),
            "write only to the latest new reservation")
    require(action != "store" or UNSIGNED in names, "checkpoint the exact inputs before sealing")
    require(path.is_file() and not path.is_symlink() and path.stat().st_size <= LIMIT, "invalid package file")
    data = ciphertext(path.read_bytes())
    if name in names:
        require(read(tip, n, name) == data, "conflicting archived bytes")
        return
    append(tip, {f"{n}/{name}": data}, f"{action.capitalize()} firmware {n} at {source}")


def main():
    os.umask(0o077)
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    commands.add_parser("plan")
    for action in ("checkpoint", "inputs", "store", "download"):
        cmd = commands.add_parser(action)
        cmd.add_argument("version", type=number)
        cmd.add_argument("source", type=sha)
        cmd.add_argument("archive", type=Path)
    args = parser.parse_args()
    if args.action == "plan":
        outputs = plan(os.environ)
        with open(os.environ["GITHUB_OUTPUT"], "a") as stream:
            for name, value in outputs.items():
                print(f"{name}={str(value).lower() if isinstance(value, bool) else value}", file=stream)
    else:
        transfer(args.action, args.version, args.source, args.archive)


if __name__ == "__main__":
    main()
