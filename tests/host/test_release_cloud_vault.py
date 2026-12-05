"""Offline release transactions. Git writes only to disposable local repositories."""
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
from urllib.error import HTTPError

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import cloud_vault as v


class Api(unittest.TestCase):
    def test_auth_only_on_direct_api_requests(self):
        url = "https://api.github.com/repos/mistaboom/mtg-tracker/releases/latest"
        response = io.BytesIO(b'{"ok":true}')
        response.status, response.url = 200, url
        with patch.dict(os.environ, GH_TOKEN="fixture-token"), patch.object(v.HTTP, "open", return_value=response) as send:
            self.assertEqual(v.public("/releases/latest"), {"ok": True})
            request = send.call_args.args[0]
            self.assertEqual(request.full_url, url)
            self.assertEqual(request.get_header("Authorization"), "Bearer fixture-token")
            self.assertNotIn("Authorization", request.headers)  # Never copied on redirect.
            self.assertRaises(ValueError, v.public, "@example.invalid")
            with patch.object(subprocess, "check_output") as child:
                v.git("status")
                self.assertNotIn("GH_TOKEN", child.call_args.kwargs["env"])

    def test_missing_token_and_rate_limits_fail_closed(self):
        with patch.object(v.HTTP, "open") as send:
            with patch.dict(os.environ, GH_TOKEN=""):
                self.assertRaises(ValueError, v.public, "")
                send.assert_not_called()
            with patch.dict(os.environ, GH_TOKEN="fixture-token"):
                for status in (302, 403, 429):
                    send.side_effect = HTTPError(v.API, status, "refused", {}, None)
                    self.assertRaises(HTTPError, v.unpublished, 13)


class Vault(unittest.TestCase):
    def patched(self, context):
        result = context.start()
        self.addCleanup(context.stop)
        return result

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        self.payload, self.restored = root / "payload", root / "restored"
        self.patched(patch.object(v, "ROOT", root))
        self.patched(patch.dict(os.environ, {
            "GIT_AUTHOR_NAME": "Test", "GIT_COMMITTER_NAME": "Test",
            "GIT_AUTHOR_EMAIL": "test@example.invalid", "GIT_COMMITTER_EMAIL": "test@example.invalid",
            "GIT_CONFIG_GLOBAL": os.devnull, "GIT_CONFIG_NOSYSTEM": "1", "GIT_ALLOW_PROTOCOL": "file",
            "GITHUB_REPOSITORY": "mistaboom/mtg-tracker", "GITHUB_REPOSITORY_ID": "1482924318",
            "GITHUB_REF": "refs/heads/main", "GITHUB_EVENT_NAME": "workflow_dispatch",
            "GITHUB_ACTOR": "mistaboom", "GITHUB_TRIGGERING_ACTOR": "mistaboom",
            "GITHUB_RUN_ATTEMPT": "1", "GITHUB_RUN_ID": "123", "GITHUB_OUTPUT": str(root / "out"),
            "MODE": "", "VERSION": "", "RETIRE_VERSION": "",
        }))
        v.git("init", "-q", "--initial-branch=main")
        v.git("init", "-q", "--bare", "remote.git")
        v.git("remote", "add", "origin", str(root / "remote.git"))
        real_oid = v.oid

        def oid(*args):
            if args[:2] == ("remote", "get-url"):
                self.assertEqual(real_oid(*args), str(root / "remote.git"))
                return "https://github.com/mistaboom/mtg-tracker"
            return real_oid(*args)

        self.patched(patch.object(v, "oid", side_effect=oid))
        self.advance()
        self.patched(patch.object(v, "BASE_SOURCE", self.source))
        self.tags = {12: self.source}
        self.latest = self.pointer = 12
        self.immutable = True
        self.staged = set()
        self.patched(patch.object(v, "public", side_effect=self.api))
        self.patched(patch.object(v, "urlopen", side_effect=self.pages))
        reservation = v.encode(version=12, purpose="published", source=self.source)
        obj = v.git("hash-object", "-w", "--stdin", data=reservation).strip()
        folder = v.git("mktree", data=b"100644 blob " + obj + b"\treservation.json\n").strip()
        tree = v.git("mktree", data=b"040000 tree " + folder + b"\t12\n").decode().strip()
        first = v.oid("commit-tree", tree, "-m", "seed")
        v.git("push", "-q", "origin", first + ":" + v.VAULT)
        self.advance()

    def advance(self):
        v.git("commit", "-qm", "Source", "--allow-empty")
        self.source = os.environ["GITHUB_SHA"] = v.oid("rev-parse", "HEAD")

    def api(self, path):
        if not path:
            return dict(id=1482924318, full_name="mistaboom/mtg-tracker", visibility="public",
                        default_branch="main")
        if path == "/git/ref/heads/main":
            return dict(object=dict(type="commit", sha=self.source))
        if path == "/releases/latest":
            return dict(tag_name=f"v{self.latest}", immutable=self.immutable, draft=False, prerelease=False)
        if path.startswith("/git/ref/tags/v"):
            n = int(path.split("/v")[-1])
            if n in self.tags:
                return dict(object=dict(type="commit", sha=self.tags[n]))
        if path == "/contents/install/index.html?ref=gh-pages":
            return dict(sha=v.blob(v.stable_pointer(self.pointer)))
        if path in self.staged:
            return {}
        raise HTTPError(path, 404, "absent", {}, None)

    def pages(self, url, timeout):
        self.assertEqual(url, v.PAGES + "install/")
        stream = io.BytesIO(v.stable_pointer(self.pointer))
        stream.url = url
        return stream

    def plan(self, **options):
        return v.plan(dict(os.environ, **options))

    def put(self, action, data, n=13, source=None):
        self.payload.write_bytes(data)
        v.transfer(action, n, source or self.source, self.payload)

    def seal(self):
        self.plan()
        self.put("checkpoint", v.MAGIC + b"original")
        self.put("store", v.MAGIC + b"signed")

    def test_rehearsal_and_migrated_verification_are_read_only(self):
        self.assertRaises(ValueError, self.plan, MODE="verify")
        v.append(v.oid("rev-parse", v.LOCAL), {"12/archive.enc": v.MAGIC + b"migrated"}, "seed archive")
        before = v.ledger()[0]
        self.assertEqual(self.plan(MODE="rehearse"), dict(version=1, source=self.source, build=True,
                         seal=False, checkpoint=False, run_id="123", publish=False))
        self.assertEqual(self.plan(MODE="verify"), dict(version=12, source=self.tags[12], build=False,
                         seal=False, checkpoint=False, run_id="123", publish=False))
        v.transfer("download", 12, self.tags[12], self.restored)
        self.assertEqual(self.restored.read_bytes(), v.MAGIC + b"migrated")
        self.assertEqual(v.ledger()[0], before)

    def test_reserve_once_then_recover_original_run_and_bytes(self):
        original = self.source
        fresh = self.plan()
        self.assertEqual(fresh, dict(version=13, source=original, build=True, seal=True,
                         checkpoint=False, run_id="123", publish=True))
        self.assertEqual(self.plan(GITHUB_RUN_ID="456"), dict(fresh, build=False))
        self.advance()
        self.assertRaises(ValueError, self.plan)
        self.assertEqual(self.plan(VERSION="13", GITHUB_RUN_ID="456"), dict(fresh, build=False))
        self.put("checkpoint", v.MAGIC + b"original", source=original)
        self.assertEqual(self.plan(VERSION="13"), dict(fresh, build=False, checkpoint=True))
        v.transfer("inputs", 13, original, self.restored)
        self.assertEqual(self.restored.read_bytes(), v.MAGIC + b"original")
        self.put("store", v.MAGIC + b"signed", source=original)
        self.assertEqual(self.plan(VERSION="13"), dict(fresh, build=False, checkpoint=True, seal=False))
        self.assertRaises(ValueError, v.transfer, "download", 13, original, self.restored)
        self.assertRaises(ValueError, self.plan)
        self.tags[13] = original
        self.latest = 13
        self.assertRaises(ValueError, self.plan)  # Promotion still pending.
        self.assertFalse(self.plan(VERSION="13")["seal"])
        self.pointer = 13
        self.assertEqual(self.plan()["version"], 14)
        self.assertEqual(self.plan(MODE="verify")["version"], 13)
        self.assertRaises(ValueError, self.plan, VERSION="13")

    def test_retire_only_a_lost_build(self):
        self.plan()
        self.staged.add("/contents/versions/13?ref=gh-pages")
        self.assertRaises(ValueError, self.plan, RETIRE_VERSION="13")
        self.staged.clear()
        self.assertEqual(self.plan(RETIRE_VERSION="13")["version"], 14)
        self.assertEqual(v.ledger()[1][13][1], {v.TICKET, v.RETIRED})
        self.assertRaises(ValueError, self.put, "checkpoint", v.MAGIC + b"late")
        self.put("checkpoint", v.MAGIC + b"checkpoint", n=14)
        self.assertRaises(ValueError, self.plan, RETIRE_VERSION="14")
        self.put("store", v.MAGIC + b"signed", n=14)
        self.assertRaises(ValueError, self.plan, RETIRE_VERSION="14")

    def test_refuse_replacement_bad_packages_or_wrong_order(self):
        self.plan()
        self.assertRaises(ValueError, self.put, "store", v.MAGIC + b"early")
        self.assertRaises(ValueError, self.put, "checkpoint", b"plaintext")
        self.assertRaises(ValueError, self.put, "checkpoint", v.MAGIC)
        self.assertRaises(ValueError, self.put, "checkpoint", v.MAGIC + b"x", source=self.tags[12])
        with patch.object(v, "LIMIT", len(v.MAGIC)):
            self.assertRaises(ValueError, self.put, "checkpoint", v.MAGIC + b"x")
        self.seal()
        head = v.ledger()[0]
        for action, data in [("checkpoint", b"original"), ("store", b"signed")]:
            self.put(action, v.MAGIC + data)
            self.assertRaises(ValueError, self.put, action, v.MAGIC + b"changed")
        self.assertEqual(v.ledger()[0], head)

    def test_dispatch_origin_and_publication_guards(self):
        initial = v.ledger()[0]
        for key, value in dict(GITHUB_REPOSITORY="fork", GITHUB_REPOSITORY_ID="1", GITHUB_REF="refs/tags/main",
                               GITHUB_EVENT_NAME="pull_request", GITHUB_ACTOR="other", GITHUB_TRIGGERING_ACTOR="other",
                               GITHUB_RUN_ATTEMPT="2", GITHUB_RUN_ID="1\nbuild=true", GITHUB_SHA=self.tags[12],
                               MODE="stable", VERSION="012", RETIRE_VERSION="12").items():
            with self.subTest(key=key):
                self.assertRaises(ValueError, self.plan, **{key: value})
        self.immutable = False
        self.assertRaises(ValueError, self.plan)
        self.immutable = True
        self.pointer = 11
        self.assertRaises(ValueError, self.plan, MODE="rehearse")
        self.pointer = 12
        self.tags[12] = self.source
        self.assertRaises(ValueError, self.plan)
        self.assertEqual(v.ledger()[0], initial)

    def test_competing_child_cannot_replace_first_reservation(self):
        parent = v.ledger()[0]
        self.plan()
        winner = v.ledger()[0]
        self.assertEqual(v.oid("rev-parse", winner + "^"), parent)
        self.assertRaises(subprocess.CalledProcessError, v.append, parent, {"13/reservation.json": b"other"}, "race")
        self.assertEqual(v.ledger()[0], winner)

    def test_refuse_rewritten_history_even_when_current_tree_matches(self):
        head = v.ledger()[0]
        tree = v.oid("rev-parse", head + "^{tree}")
        empty = v.git("mktree", data=b"").decode().strip()
        deleted = v.oid("commit-tree", empty, "-p", head, "-m", "delete")
        restored = v.oid("commit-tree", tree, "-p", deleted, "-m", "restore")
        v.git("update-ref", v.LOCAL, restored)
        with self.assertRaisesRegex(ValueError, "append-only"):
            self.plan()

    def test_refuse_moved_main_and_unexpected_origin(self):
        self.source = self.tags[12]
        with self.assertRaisesRegex(ValueError, "main advanced"):
            self.plan()
        with patch.object(v, "oid", return_value="https://github.com/other/repository"):
            with self.assertRaisesRegex(ValueError, "origin"):
                self.plan()

    def test_actions_outputs(self):
        with patch.object(sys, "argv", ["cloud_vault.py", "plan"]):
            v.main()
        self.assertEqual(set(Path(os.environ["GITHUB_OUTPUT"]).read_text().splitlines()),
                         {"version=13", "source=" + self.source, "run_id=123", "build=true",
                          "seal=true", "checkpoint=false", "publish=true"})


if __name__ == "__main__":
    unittest.main()
