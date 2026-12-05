"""No accounts, credentials, hardware, or network required for the transaction tests."""
import io
import json
import os
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import release_publish as p


def validation(n):
    return f'<a href="../validation/{n}/">Validation</a>'.encode()


SOURCE, MAIN, OTHER = "a" * 40, "b" * 40, "c" * 40
ROOT = {p.POINTER: b"waiting", "README.md": b"readme"}
SITE = {"index.html": b"installer", "tracker.bin": b"factory"}
ASSETS = {"tracker.bin": b"app", "tracker.manifest": b"signature"}


class Public:
    def __init__(self):
        self.tip = "root"
        self.trees = {"root": {k: p.blob(v) for k, v in ROOT.items()}}
        self.history, self.tags, self.releases, self.assets = {}, {}, {}, {}
        self.events = []

    def pages_head(self):
        return self.tip

    def tree(self, commit):
        return self.trees[commit]

    def commit(self, parent, files, message):
        assert self.tip == parent
        self.tip = str(len(self.trees))
        self.trees[self.tip] = {**self.trees[parent], **{k: p.blob(v) for k, v in files.items()}}
        for name in files:
            self.history[name] = dict(sha=self.tip, commit=dict(message=message))
        self.events.append("pointer" if p.POINTER in files else "stage")
        return self.tip

    def all(self, path):
        if path == "/tags":
            return [dict(name=t) for t in self.tags]
        if path == "/releases":
            return list(self.releases.values())
        return self.assets[path.split("/")[2]]

    def api(self, path, method="GET", data=None):
        if path == "":
            return dict(full_name=p.REPO, visibility="public", default_branch="main")
        if path == "/git/ref/heads/main":
            return dict(object=dict(type="commit", sha=MAIN))
        if path.startswith("/compare/"):
            assert path.endswith("..." + MAIN + "?per_page=1")
            return dict(status="ahead" if path.startswith("/compare/" + SOURCE) else "diverged",
                        merge_base_commit=dict(sha=SOURCE))
        if path.startswith("/commits?"):
            return [self.history[path.split("path=")[1].split("&")[0]]]
        if path == "/git/refs":
            self.tags[data["ref"].split("/")[-1]] = data["sha"]
            self.events.append("tag")
        elif path.startswith("/git/ref/tags/"):
            return dict(object=dict(type="commit", sha=self.tags[path.split("/")[-1]]))
        elif path == "/releases":
            rid = str(len(self.releases))
            self.events.append("draft")
            self.assets[rid] = []
            self.releases[rid] = dict(id=rid, **data)
            return self.releases[rid]
        elif "/assets?" in path:
            self.events.append("upload")
            self.assets[path.split("/")[2]].append(dict(name=path.split("=")[1], size=len(data),
                state="uploaded", digest="sha256:" + p.sha(data)))
        else:
            release = self.releases[path.split("/")[-1]]
            if method == "PATCH":
                self.events.append("release")
                release.update(data)
                release["immutable"] = True
            return release


class Transaction(unittest.TestCase):
    def setUp(self):
        self.gh = Public()
        # Simulated publication must never print a real deployment success line.
        quiet = patch.object(p, "print", create=True)
        quiet.start()
        self.addCleanup(quiet.stop)
        for name, fn in [
            ("browser", lambda prefix, files, promoted, test: self.gh.events.append("browser")),
            ("anonymous", lambda *args: self.gh.events.append("anonymous")),
            ("wait_for", lambda label, check: check()),
        ]:
            patcher = patch.object(p, name, fn)
            patcher.start()
            self.addCleanup(patcher.stop)

    def publish(self, n=8, test=True, source=SOURCE):
        p.publish(self.gh, n, test, ROOT, SITE, ASSETS, validation, source)

    def test_validation_then_stable_then_retry(self):
        self.publish()
        self.assertEqual(self.gh.events, ["stage", "browser", "tag", "draft", "upload", "upload",
                                          "release", "anonymous", "pointer", "browser"])
        self.assertEqual(self.gh.tags["v8"], SOURCE)
        self.assertEqual(self.gh.releases["0"]["target_commitish"], SOURCE)
        self.assertEqual(self.gh.releases["0"]["make_latest"], "false")
        self.publish(9, False)
        self.assertEqual(self.gh.releases["1"]["make_latest"], "true")
        self.gh.events.clear()
        self.publish(9, False)
        self.assertEqual(self.gh.events, ["browser", "anonymous", "browser"])
        with self.assertRaises(ValueError):
            self.publish()
        with self.assertRaises(ValueError):
            self.publish(10)

    def test_invalid_or_unmerged_source_rejected_before_write(self):
        for source in ("main", SOURCE[:8], OTHER):
            with self.assertRaises(ValueError):
                self.publish(source=source)
        self.assertEqual(self.gh.events, [])

    def test_retry_cannot_switch_source_before_tag(self):
        with patch.object(p, "browser", side_effect=ValueError), self.assertRaises(ValueError):
            self.publish()
        with self.assertRaisesRegex(ValueError, "ambiguous public staging commit"):
            self.publish(source=MAIN)
        self.assertEqual(self.gh.events, ["stage"])
        self.publish(source=SOURCE)
        self.assertEqual(self.gh.tags["v8"], SOURCE)

    def test_manual_guide_transition_only_on_fresh_stage(self):
        import distribution
        guide = distribution.root_files()[p.RECOVERY]
        with patch.dict(ROOT, {p.RECOVERY: guide}):
            tree = self.gh.tree(self.gh.tip)
            tree[p.RECOVERY] = p.blob(b"unexpected guide")
            with self.assertRaisesRegex(ValueError, "public root"):
                self.publish(13, False)
            tree[p.RECOVERY] = p.PRE_MANUAL_GUIDE
            tree["README.md"] = p.blob(b"unreviewed")
            with self.assertRaisesRegex(ValueError, "public root"):
                self.publish(13, False)
            self.assertEqual(self.gh.events, [])

            tree["README.md"] = p.blob(ROOT["README.md"])
            tree["versions/12/index.html"] = p.blob(b"historical")
            self.publish(13, False)
            final = self.gh.tree(self.gh.tip)
            self.assertEqual(final[p.RECOVERY], p.blob(guide))
            self.assertEqual(final["versions/12/index.html"], tree["versions/12/index.html"])
            self.assertEqual(self.gh.history[p.RECOVERY], self.gh.history["versions/13/index.html"])
            self.gh.events.clear()
            self.publish(13, False)
            self.assertEqual(self.gh.events, ["browser", "anonymous", "browser"])
            self.gh.events.clear()
            final[p.RECOVERY] = p.PRE_MANUAL_GUIDE
            with self.assertRaisesRegex(ValueError, "changed since staging"):
                self.publish(13, False)
            self.assertEqual(self.gh.events, [])

    def test_unexpected_pages_root_rejected_before_write(self):
        self.gh.tree(self.gh.tip)["main/main.c"] = "unexpected"
        with self.assertRaisesRegex(ValueError, "unexpected file"):
            self.publish()
        self.assertEqual(self.gh.events, [])

    def test_only_pages_branch_receives_commits(self):
        gh = p.Github("unused")
        with patch.object(gh, "api") as api:
            api.side_effect = [dict(object=dict(sha="old")), dict(sha=p.blob(b"ok")),
                               dict(tree=dict(sha="base")), dict(sha="tree"), dict(sha="new"), {}]
            self.assertEqual(gh.pages_head(), "old")
            gh.commit("old", {"index.html": b"ok"}, "stage")
            self.assertEqual(api.call_args_list[0].args, ("/git/ref/heads/gh-pages",))
            self.assertEqual(api.call_args_list[-2].args,
                             ("/git/commits", "POST", dict(message="stage", tree="tree", parents=["old"])))
            self.assertEqual(api.call_args_list[-1].args,
                             ("/git/refs/heads/gh-pages", "PATCH", dict(sha="new", force=False)))

    def test_unlocked_release_blocks_promotion(self):
        with patch.object(p, "anonymous", side_effect=ValueError), self.assertRaises(ValueError):
            self.publish()
        self.gh.releases["0"]["immutable"] = False
        with self.assertRaisesRegex(ValueError, "locked"):
            self.publish()
        self.assertNotIn("pointer", self.gh.events)

    def test_partial_draft_reuses_assets(self):
        original = self.gh.api

        def fail(*args):
            response = original(*args)
            if "/assets?" in args[0]:
                raise TimeoutError
            return response

        with patch.object(self.gh, "api", fail), self.assertRaises(TimeoutError):
            self.publish()
        self.publish()
        self.assertEqual(self.gh.events.count("upload"), 2)
        self.assertEqual(self.gh.events.count("stage"), 1)

    def test_checks_fail_closed(self):
        with patch.object(p, "browser", side_effect=ValueError), self.assertRaises(ValueError):
            self.publish()
        self.assertEqual(self.gh.events, ["stage"])
        with patch.object(p, "anonymous", side_effect=ValueError), self.assertRaises(ValueError):
            self.publish()
        self.assertNotIn("pointer", self.gh.events)
        self.publish()
        self.assertEqual(self.gh.events.count("release"), 1)
        self.assertEqual(self.gh.events.count("pointer"), 1)

    def test_conflicts_and_missing_published_asset(self):
        self.publish()
        self.gh.events.clear()
        source = self.gh.tags["v8"]
        self.gh.tags["v8"] = "root"
        with self.assertRaisesRegex(ValueError, "conflicting release tag"):
            self.publish()
        self.gh.tags["v8"] = source
        self.gh.tree(self.gh.tip)["validation/8/extra"] = "unexpected"
        with self.assertRaisesRegex(ValueError, "conflicting versioned"):
            self.publish()
        del self.gh.tree(self.gh.tip)["validation/8/extra"]
        self.gh.assets["0"][0]["digest"] = "sha256:changed"
        with self.assertRaisesRegex(ValueError, "conflicting or incomplete"):
            self.publish()
        self.gh.assets["0"].pop(0)
        with self.assertRaisesRegex(ValueError, "published release is incomplete"):
            self.publish()
        self.assertEqual(set(self.gh.events), {"browser"})

    def test_orphan_tag_refused_before_write(self):
        self.gh.tags["v8"] = "root"
        with self.assertRaises(ValueError):
            self.publish()
        self.assertEqual(self.gh.events, [])


class Response(io.BytesIO):
    def __init__(self, status, body=b"", location=None):
        from email.message import Message
        super().__init__(body)
        self.status = status
        self.headers = Message()
        self.headers["Content-Length"] = str(len(body))
        if location:
            self.headers["Location"] = location


class PagesCommit(unittest.TestCase):
    def setUp(self):
        delay = patch.object(p.time, "sleep")
        self.sleep = delay.start()
        self.addCleanup(delay.stop)

    def replies(self, *responses):
        return [Response(201, json.dumps(dict(sha=p.blob(b"ok"))).encode()),
                Response(200, b'{"tree":{"sha":"base"}}'), Response(201, b'{"sha":"tree"}'), *responses]

    def commit(self):
        return p.Github("unused").commit("old", {"index.html": b"ok"}, "stage")

    def test_explicit_bot_retry_keeps_tree_parent_and_fast_forward(self):
        rejected = Response(422, b'{"message":"Validation failed","errors":["author email SECRET"]}')
        rejected.headers["X-GitHub-Request-Id"] = "ABCD:123:4:5:6"
        replies = self.replies(rejected, Response(201, b'{"sha":"new"}'), Response(200, b"{}"))
        with patch.object(p, "request", side_effect=replies) as send, patch("builtins.print") as log:
            self.assertEqual(self.commit(), "new")
        self.assertIn("ABCD:123:4:5:6", str(log.call_args))
        self.assertIn("author", str(log.call_args))
        self.assertNotIn("SECRET", str(log.call_args))
        first, retry, update = [call.args[0] for call in send.call_args_list[-3:]]
        self.assertEqual((first.method, first.selector), ("POST", f"/repos/{p.REPO}/git/commits"))
        self.assertEqual((retry.method, retry.selector), (first.method, first.selector))
        bot = dict(name="mistaboom-mtg-tracker-releases[bot]",
                   email="364689029+mistaboom-mtg-tracker-releases[bot]@users.noreply.github.com")
        self.assertEqual(json.loads(retry.data), dict(json.loads(first.data), author=bot, committer=bot))
        self.assertEqual((update.method, update.selector, json.loads(update.data)),
                         ("PATCH", f"/repos/{p.REPO}/git/refs/heads/gh-pages", dict(sha="new", force=False)))

    def test_repeat_rejection_stops_before_ref_and_keeps_errors_private(self):
        error = Response(422, b'{"message":"SECRET"}')
        error.headers["X-GitHub-Request-Id"] = "SECRET"
        with patch.object(p, "request", side_effect=self.replies(Response(422, b"author"), error)) as send, patch("builtins.print"):
            with self.assertRaisesRegex(ValueError, "422") as caught:
                self.commit()
        self.assertNotIn("SECRET", str(caught.exception))
        self.assertEqual(send.call_count, 5)
        self.assertTrue(all(call.args[0].method != "PATCH" for call in send.call_args_list))

    def test_no_retry_on_throttling_or_unrelated_errors(self):
        blocked = Response(422, b"author")
        blocked.headers["Retry-After"] = "60"
        exhausted = Response(422, b"author")
        exhausted.headers["X-RateLimit-Remaining"] = "0"
        for response in (blocked, exhausted, Response(422), Response(422, b"author spam"), Response(422, b"invalid parent"),
                         Response(403), Response(429)):
            with patch.object(p, "request", side_effect=self.replies(response)) as send:
                with self.assertRaises(ValueError):
                    self.commit()
                self.assertEqual(send.call_count, 4)

    def test_space_writes_including_failed_commits_without_delaying_reads(self):
        gh = p.Github("unused")
        replies = [Response(422, b"author")] + [Response(200, b"{}") for _ in range(3)]
        with patch.object(p, "request", side_effect=replies), patch.object(p.time, "monotonic") as clock:
            clock.return_value = 10
            with self.assertRaises(p.CommitRejected):
                gh.api("/git/commits", "POST", {})
            gh.api("/git/ref/heads/gh-pages")
            self.sleep.assert_not_called()
            clock.return_value = 10.25
            gh.api("/git/commits", "POST", {})
            self.sleep.assert_called_once_with(0.75)
            clock.return_value = 12
            gh.api("/git/refs/heads/gh-pages", "PATCH", {})
            self.sleep.assert_called_once_with(0.75)


class Downloads(unittest.TestCase):
    def test_tracker_compatible_redirects_and_hashes(self):
        for redirect, body, valid in [
            ("https://release-assets.githubusercontent.com/asset?temporary=value", b"app", True),
            ("https://release-assets.githubusercontent.com.example.org/asset", b"app", False),
            ("https://objects.githubusercontent.com/asset", b"wrong", False),
        ]:
            replies = [Response(302, location=p.WEB + "/tag/v9"),
                       Response(302, location=redirect), Response(200, body)]
            with patch.object(p, "request", side_effect=replies), patch.object(p, "print", create=True):
                if valid:
                    p.anonymous("v9", {"tracker.bin": b"app"}, False)
                else:
                    with self.assertRaises(ValueError):
                        p.anonymous("v9", {"tracker.bin": b"app"}, False)


@unittest.skipUnless(os.environ.get("TEST_PAGES_BROWSER") == "1", "requires Node Playwright and Chromium")
class Browser(unittest.TestCase):
    def test_real_fetch_from_loopback_and_corruption(self):
        from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
        from functools import partial
        from tempfile import TemporaryDirectory
        from threading import Thread
        from subprocess import CalledProcessError
        with TemporaryDirectory() as folder:
            handler = partial(SimpleHTTPRequestHandler, directory=folder)
            server = ThreadingHTTPServer(("127.0.0.1", 0), handler)
            self.addCleanup(server.server_close)
            self.addCleanup(server.shutdown)
            Thread(target=server.serve_forever, daemon=True).start()
            base = f"http://127.0.0.1:{server.server_port}/mtg-tracker/"
            parts = [dict(path=str(i), sha256=p.sha(bytes([i])), size=1) for i in range(5)]
            plan = json.dumps(dict(version="8", fixture=False,
                builds=[dict(chipFamily="ESP32-S3", parts=parts)])).encode()
            config = dict(version="8", fixture=False, manifest="./manifest.json", sha256=p.sha(plan))
            for test in (True, False):
                prefix = "validation/8/" if test else "versions/8/"
                page = b'<button id="choose">Choose</button><script type="module" src="index.js"></script>'
                files = {prefix + "index.html": page, prefix + "index.js": b"",
                         prefix + "release.js": ("export default " + json.dumps(config)).encode(),
                         prefix + "manifest.json": plan,
                         p.POINTER: validation(8) if test else p.stable_pointer(8)}
                files.update({prefix + str(i): bytes([i]) for i in range(5)})
                for name, data in files.items():
                    path = Path(folder, "mtg-tracker", name)
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_bytes(data)
                with patch.object(p, "PAGES", base):
                    p.browser(prefix, files, True, test)
                    Path(folder, "mtg-tracker", prefix, "0").write_bytes(b"corrupt")
                    with self.assertRaises(CalledProcessError):
                        p.browser(prefix, files, False, test)


if __name__ == "__main__":
    unittest.main()
