#!/usr/bin/env python3
"""Publish a previously verified private archive. No signing or build credentials here."""
import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import time
from urllib.error import HTTPError, URLError
from urllib.parse import quote, urlsplit
from urllib.request import build_opener, HTTPRedirectHandler, Request

REPO = "mistaboom/mtg-tracker"
PAGES = "https://mistaboom.github.io/mtg-tracker/"
WEB = f"https://github.com/{REPO}/releases"
POINTER = "install/index.html"
# Git blob of the recovery guide generated before Settings → Update (82901eb).
# Permit only this predecessor when staging a new version with the revised guide.
RECOVERY = "recovery/index.html"
PRE_MANUAL_GUIDE = "c121af8443f362af43fedbb9d42f6df4829bdbcc"
# The publisher installation's public bot identity, also the author of the v11 Pages commits.
PUBLISHER = dict(name="mistaboom-mtg-tracker-releases[bot]",
                 email="364689029+mistaboom-mtg-tracker-releases[bot]@users.noreply.github.com")
REDIRECT = (301, 302, 303, 307, 308)
CDN = {"release-assets.githubusercontent.com", "objects.githubusercontent.com",
       "github-releases.githubusercontent.com"}


def require(ok, why):
    if not ok:
        raise ValueError(why)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def blob(data):
    # Git object identity for comparison with the public tree. SHA-256 is
    # independently checked against each deployed file in Chromium.
    return hashlib.sha1(f"blob {len(data)}\0".encode() + data).hexdigest()


class Direct(HTTPRedirectHandler):
    # Never forward an API header. Inspect anonymous redirects just as fw_http does.
    def redirect_request(self, *args):
        return None


HTTP = build_opener(Direct())


def request(req):
    try:
        return HTTP.open(req, timeout=45)
    except HTTPError as e:
        return e
    except (OSError, URLError, ValueError):
        # A signed release redirect may contain a short-lived CDN query.
        raise RuntimeError("HTTPS request failed") from None


class CommitRejected(ValueError):
    """GitHub rejected creation of the commit object before any ref update."""


def commit_error(response):
    # Error messages can echo input. Log only fixed categories and GitHub's request ID.
    body = response.read(8192).lower()
    reasons = [word for word in ("author", "committer", "email", "signature", "parent", "tree",
                                 "validation", "protected", "ruleset", "spam", "abuse", "rate limit")
               if word.encode() in body]
    if "Retry-After" in response.headers or response.headers.get("X-RateLimit-Remaining") == "0":
        reasons.append("rate limit")
    request_id = response.headers.get("X-GitHub-Request-Id", "")
    if re.fullmatch(r"[0-9a-fA-F]{1,16}(:[0-9a-fA-F]{1,16}){4}", request_id):
        reasons.append("request " + request_id)
    detail = ", ".join(reasons) or "unspecified validation failure"
    message = f"GitHub POST /git/commits failed (422) ({detail})"
    if any(word in reasons for word in ("parent", "tree", "protected", "ruleset", "spam", "abuse", "rate limit")):
        return ValueError(message)
    if any(word in reasons for word in ("author", "committer", "email", "signature")):
        return CommitRejected(message)
    return ValueError(message)


class Github:
    def __init__(self, token):
        self.token = token
        self.next_write = 0

    def api(self, path, method="GET", data=None):
        upload = isinstance(data, bytes)
        host = "uploads.github.com" if upload else "api.github.com"
        headers = {"Authorization": "Bearer " + self.token, "Accept": "application/vnd.github+json",
                   "X-GitHub-Api-Version": "2022-11-28",
                   "Content-Type": "application/octet-stream" if upload else "application/json"}
        body = data if upload or data is None else json.dumps(data).encode()
        req = Request(f"https://{host}/repos/{REPO}{path}", body, headers, method=method)
        # GitHub recommends at least one second between repeated writes. Include
        # the object uploads and the single possible commit retry in that limit.
        if method != "GET":
            delay = self.next_write - time.monotonic()
            if delay > 0:
                time.sleep(delay)
        with request(req) as r:
            if method != "GET":
                self.next_write = time.monotonic() + 1
            if r.status == 422 and method == "POST" and path == "/git/commits":
                raise commit_error(r)
            require(200 <= r.status < 300, f"GitHub {method} {path} failed ({r.status})")
            return json.load(r)

    def all(self, path):
        page = 1
        while True:
            chunk = self.api(f"{path}?per_page=100&page={page}")
            yield from chunk
            if len(chunk) < 100:
                return
            page += 1

    def pages_head(self):
        return self.api("/git/ref/heads/gh-pages")["object"]["sha"]

    def tree(self, commit):
        tree = self.api("/git/commits/" + commit)["tree"]["sha"]
        result = self.api(f"/git/trees/{tree}?recursive=1")
        require(not result["truncated"], "public tree too large to verify")
        files = {}
        for item in result["tree"]:
            if item["type"] != "tree":
                require(item["mode"] == "100644", "unexpected mode in public distribution")
                files[item["path"]] = item["sha"]
        return files

    def commit(self, parent, files, message):
        changes = []
        for name, data in sorted(files.items()):
            obj = self.api("/git/blobs", "POST",
                           dict(encoding="base64", content=base64.b64encode(data).decode()))
            require(obj["sha"] == blob(data), f"Git blob mismatch for {name}")
            changes.append(dict(path=name, mode="100644", type="blob", sha=obj["sha"]))
        tree = self.api("/git/commits/" + parent)["tree"]["sha"]
        tree = self.api("/git/trees", "POST", dict(base_tree=tree, tree=changes))["sha"]
        commit = dict(message=message, tree=tree, parents=[parent])
        try:
            # Let GitHub attribute and sign the installation's commit when possible.
            new = self.api("/git/commits", "POST", commit)["sha"]
        except CommitRejected as error:
            # Retry this object once with explicit attribution. This Pages commit
            # may be unsigned. The verified firmware bytes and ref checks stay intact.
            print(f"{error}. Retrying with the publisher bot identity (Pages commit may be unsigned).")
            new = self.api("/git/commits", "POST", dict(commit, author=PUBLISHER, committer=PUBLISHER))["sha"]
        # A concurrent advance is a non-fast-forward. Never replace it.
        self.api("/git/refs/heads/gh-pages", "PATCH", dict(sha=new, force=False))
        return new


def stable_pointer(version):
    return (f'<!doctype html><html lang="en"><meta charset="utf-8">'
            f'<meta name="viewport" content="width=device-width,initial-scale=1">'
            f'<title>Install MTG Tracker</title>'
            f'<meta http-equiv="refresh" content="0;url=../versions/{version}/">'
            f'<a href="../versions/{version}/">Install MTG Tracker {version}</a></html>\n').encode()


def check_assets(gh, release, expected):
    present = set()
    for item in gh.all(f"/releases/{release['id']}/assets"):
        name = item["name"]
        require(name in expected and name not in present, "unexpected or duplicate release asset")
        require(item["state"] == "uploaded" and item["size"] == len(expected[name])
                and item.get("digest") == "sha256:" + sha(expected[name]),
                f"conflicting or incomplete release asset {name}")
        present.add(name)
    missing = expected.keys() - present
    require(release["draft"] or not missing, "published release is incomplete")
    return missing


def release_pair(gh, tag, commit, validation, prefix, assets, existing):
    title = f"MTG Tracker {tag}" + (" (validation only)" if validation else "")
    body = (f"[Browser installer]({PAGES}{prefix}) for new Waveshare ESP32-S3-Touch-AMOLED-2.16 "
            "boards. Factory installation erases all data. Factory hardware verification remains "
            "outstanding. Existing trackers use the signed OTA pair. See NOTICES.txt.")
    if existing is None:
        existing = gh.api("/releases", "POST", dict(tag_name=tag, target_commitish=commit,
                          name=title, body=body, draft=True, prerelease=validation))
    rid = existing["id"]
    require(existing["tag_name"] == tag and existing["prerelease"] == validation
            and existing["name"] == title and existing["body"] == body,
            "conflicting release or draft")
    for name in sorted(check_assets(gh, existing, assets)):
        gh.api(f"/releases/{rid}/assets?name={quote(name)}", "POST", assets[name])
    require(not check_assets(gh, existing, assets), "missing draft assets")
    check_tag(gh, tag, commit)
    if existing["draft"]:
        gh.api(f"/releases/{rid}", "PATCH", dict(draft=False, prerelease=validation,
               make_latest="false" if validation else "true"))
    final = gh.api(f"/releases/{rid}")
    require(not final["draft"] and final["tag_name"] == tag and final["prerelease"] == validation,
            "release state changed")
    require(final.get("immutable") is True, "GitHub has not locked the published tag and assets")
    check_assets(gh, final, assets)


def check_source(gh, source):
    require(re.fullmatch(r"[0-9a-f]{40}", source), "supply the full public source commit SHA")
    tip = gh.api("/git/ref/heads/main")["object"]
    require(tip["type"] == "commit", "expected public main to point to a commit")
    if tip["sha"] != source:
        # Compare immutable object IDs. A release can outlive newer commits on main.
        comparison = gh.api(f"/compare/{source}...{tip['sha']}?per_page=1")
        require(comparison["status"] == "ahead" and comparison["merge_base_commit"]["sha"] == source,
                "reviewed source is outside public main history")


def check_tag(gh, tag, commit):
    obj = gh.api("/git/ref/tags/" + tag)["object"]
    require(obj["type"] == "commit" and obj["sha"] == commit, "conflicting release tag")


def anonymous(tag, assets, validation):
    # Use the ordinary public URLs and HTTP/1.1, without any auth or cookies.
    with request(WEB + "/latest") as r:
        loc = r.headers.get("Location", "")
        short = WEB.removeprefix("https://github.com")
        target = (WEB + "/tag/" + tag, short + "/tag/" + tag)
        if validation:
            # Validation precedes the first stable release. These are the only
            # empty-feed forms understood by the firmware.
            empty = (WEB, WEB + "/", short, short + "/")
            require(r.status == 404 or (r.status in REDIRECT and loc in empty),
                    "expected an empty stable feed during validation")
        else:
            require(r.status in REDIRECT and loc in target, "Latest does not resolve to the new tag")
    for name, data in sorted(assets.items()):
        url = f"{WEB}/download/{tag}/{name}"
        hosts = []
        for hop in range(4):
            hosts.append(urlsplit(url).netloc)
            with request(url) as r:
                if r.status == 200:
                    length = r.headers.get_all("Content-Length", [])
                    transfer = r.headers.get_all("Transfer-Encoding", [])
                    require(not r.headers.get("Content-Range")
                            and r.headers.get("Content-Encoding", "identity").lower() == "identity"
                            and ((not transfer and length == [str(len(data))])
                                 or (not length and [t.lower() for t in transfer] == ["chunked"])),
                            f"unsupported asset framing for {name}")
                    require(r.read(len(data) + 1) == data, f"anonymous byte mismatch for {name}")
                    print(f"Anonymous {tag}/{name} SHA-256 {sha(data)} via {' -> '.join(hosts)}")
                    break
                require(r.status in REDIRECT and hop < 3, f"anonymous download failed for {name}")
                url = r.headers.get("Location", "")
                u = urlsplit(url)
                require(u.netloc in CDN and url.startswith("https://" + u.netloc + "/")
                        and 1 < len(u.path) and not u.path.startswith("//") and len(url) < 4096
                        and re.fullmatch(r"[!-~]+", url) and "#" not in url and "\\" not in url,
                        "redirect outside the tracker allowlist")


def browser(prefix, files, promoted, validation):
    payload = dict(base=PAGES, prefix=prefix, promoted=promoted, validation=validation,
                   hashes={p: sha(d) for p, d in files.items() if not p.endswith(".nojekyll")})
    # Launch Chromium without publisher credentials, even in its environment.
    env = {k: v for k, v in os.environ.items() if k in
           ("HOME", "PATH", "NODE_PATH", "PLAYWRIGHT_BROWSERS_PATH", "TMPDIR", "LANG")}
    subprocess.run(["node", Path(__file__).with_name("verify_pages.cjs")],
                   input=json.dumps(payload).encode(), check=True, timeout=120, env=env)


def wait_for(label, check):
    # A branch update may take minutes to deploy. Retrying a read never mutates a release.
    end = time.monotonic() + 900
    while True:
        try:
            return check()
        except (ValueError, RuntimeError, OSError, subprocess.SubprocessError) as err:
            if time.monotonic() >= end:
                raise
            print(f"Waiting for {label} ({type(err).__name__})", flush=True)
            time.sleep(15)


def publish(gh, version, validation, root, versioned, assets, validation_pointer, source):
    tag = f"v{version}"
    prefix = ("validation" if validation else "versions") + f"/{version}/"
    target = validation_pointer(version) if validation else stable_pointer(version)
    files = {prefix + p: data for p, data in versioned.items()}
    require(all(re.fullmatch(r"[A-Za-z0-9_.-]+(?:/[A-Za-z0-9_.-]+)*", p)
                and not {".", ".."}.intersection(p.split("/")) for p in files), "unsafe site path")
    repo = gh.api("")
    require(repo["full_name"] == REPO and repo["visibility"] == "public"
            and repo["default_branch"] == "main", "unexpected distribution repository")
    check_source(gh, source)
    head = gh.pages_head()
    tree = gh.tree(head)
    root_changes = {p: d for p, d in root.items() if p != POINTER and tree.get(p) != blob(d)}
    require(not root_changes or (root_changes.keys() == {RECOVERY} and tree.get(RECOVERY) == PRE_MANUAL_GUIDE),
            "install or review the public root files before releasing")
    pointers = {blob(root[POINTER])}
    for p in tree:
        m = re.fullmatch(r"(versions|validation)/([1-9][0-9]*)/(.+)", p)
        if not m:
            require(p in root, "unexpected file outside version directories on gh-pages")
            continue
        kind, number, path = m.groups()
        n = int(number)
        require(n < version or (n == version and p.startswith(prefix)), "newer or conflicting Pages version")
        if path == "index.html":
            if kind == "versions":
                require(not validation, "validation cannot replace a stable installer")
                pointers.add(blob(stable_pointer(n)))
            else:
                pointers.add(blob(validation_pointer(n)))
    require(tree.get(POINTER) in pointers, "unexpected installer pointer")
    tags = [t["name"] for t in gh.all("/tags")]
    releases = list(gh.all("/releases"))
    for other in tags + [r["tag_name"] for r in releases]:
        require(re.fullmatch(r"v[1-9][0-9]*", other) and int(other[1:]) <= version,
                "unexpected or newer public tag or release")
    matching = [r for r in releases if r["tag_name"] == tag]
    require(len(matching) <= 1, "multiple releases for this tag")
    current = {p: oid for p, oid in tree.items() if p.startswith(prefix)}
    message = f"Stage {tag} at {prefix} from public source {source}"
    if current:
        require(not root_changes, "public root files changed since staging")
        require(current == {p: blob(d) for p, d in files.items()}, "conflicting versioned Pages files")
        # A retry must use the same source even if interrupted before tag creation.
        history = gh.api(f"/commits?sha={head}&path={quote(prefix + 'index.html')}&per_page=2")
        require(len(history) == 1 and history[0]["commit"]["message"] == message,
                "ambiguous public staging commit")
        stage = history[0]["sha"]
        require({p: v for p, v in gh.tree(stage).items() if p.startswith(prefix)} == current,
                "versioned directory changed since staging")
    else:
        require(tag not in tags and not matching, "tag or release already exists without matching Pages")
        head = gh.commit(head, {**root_changes, **files}, message)
    if tag in tags:
        check_tag(gh, tag, source)
    else:
        require(not matching, "release is missing its original tag")
    public = {**root, **files}
    del public[POINTER]
    wait_for("versioned Pages in Chromium", lambda: browser(prefix, public, False, validation))
    require(gh.pages_head() == head, "gh-pages advanced during staging")
    check_source(gh, source)
    if tag not in tags:
        gh.api("/git/refs", "POST", dict(ref="refs/tags/" + tag, sha=source))
    check_tag(gh, tag, source)
    release_pair(gh, tag, source, validation, prefix, assets, matching[0] if matching else None)
    wait_for("anonymous release verification", lambda: anonymous(tag, assets, validation))
    check_tag(gh, tag, source)
    require(gh.pages_head() == head, "gh-pages advanced before promotion")
    if tree.get(POINTER) != blob(target):
        head = gh.commit(head, {POINTER: target}, f"Link the verified {tag} installer")
    public[POINTER] = target
    wait_for("promoted Pages in Chromium", lambda: browser(prefix, public, True, validation))
    check_tag(gh, tag, source)
    require(gh.pages_head() == head, "gh-pages advanced during final verification")
    print(f"Verified {WEB}/tag/{tag} at source {source} and {PAGES}{prefix} at gh-pages {head}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("version")
    parser.add_argument("out", type=Path)
    parser.add_argument("channel", choices=("validation", "stable"))
    parser.add_argument("--source", required=True, help="full reviewed public commit SHA on main")
    args = parser.parse_args()
    require(re.fullmatch("[1-9][0-9]{0,9}", args.version) and int(args.version) <= 0xffffffff,
            "expected a canonical positive uint32")
    token = os.environ.pop("GH_TOKEN")
    import distribution
    import fw_factory
    n, validation = int(args.version), args.channel == "validation"
    out = args.out
    plan = fw_factory.verify_factory(out / "build", out / "assets",
                                     out / "site/releases" / args.version)
    require(plan["version"] == args.version, "archive version mismatch")
    versioned = distribution.version_files(out / "site", n, validation)
    assets = {name: (out / "assets" / name).read_bytes() for name in ("tracker.bin", "tracker.manifest")}
    for name, data in assets.items():
        require(versioned[f"releases/{n}/{name}"] == data, "browser and OTA bytes differ")
    assets["NOTICES.txt"] = versioned["NOTICES.txt"]
    assets["SHA256SUMS"] = "".join(f"{sha(d)}  {p}\n" for p, d in sorted(assets.items())).encode()
    publish(Github(token), n, validation, distribution.root_files(), versioned, assets,
            distribution.validation_pointer, args.source)


if __name__ == "__main__":
    main()
