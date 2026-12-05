"""Guard the release workflow's trust boundaries without loading third-party YAML."""
from pathlib import Path
import re
from textwrap import dedent
import unittest

WORKFLOWS = Path(__file__).resolve().parents[2] / ".github/workflows"


def workflow(path):
    return "\n".join(line.rstrip() for line in path.read_text().splitlines()
                     if line.strip() and not line.lstrip().startswith("#"))


def field(text, name):
    # Match a single field at this indentation level in the checked-in block style.
    value, = re.findall(rf"^{re.escape(name)}: *([^\n]*(?:\n +[^\n]*)*)", text, re.M)
    return dedent(value.lstrip("\n"))


def step(job, needle):
    matches = [s for s in re.split(r"^- ", field(job, "steps"), flags=re.M) if needle in s]
    match, = matches
    return dedent("  " + match)


class ReleaseWorkflow(unittest.TestCase):
    def setUp(self):
        self.flow = workflow(WORKFLOWS / "release.yml")
        jobs = field(self.flow, "jobs")
        self.jobs = {name: field(jobs, name) for name in re.findall(r"^([\w-]+):", jobs, re.M)}

    def test_owner_dispatch_only_and_no_concurrent_or_repeated_builds(self):
        events = field(self.flow, "on")
        self.assertEqual(re.findall(r"^(\S+):", events, re.M), ["workflow_dispatch"])
        self.assertEqual(field(self.flow, "permissions"), "{}")
        concurrency = field(self.flow, "concurrency")
        self.assertEqual(field(concurrency, "cancel-in-progress"), "false")
        self.assertNotIn("${{", field(concurrency, "group"))

        plan = self.jobs["plan"]
        guards = field(plan, "if")
        self.assertNotIn("||", guards)
        for key, value in (("repository_id", "1482924318"), ("repository", "mistaboom/mtg-tracker"),
                           ("ref", "refs/heads/main"), ("actor", "mistaboom"), ("triggering_actor", "mistaboom")):
            self.assertIn(f"github.{key} == '{value}'", guards)
        self.assertIn("cloud_vault.py plan", plan)
        self.assertEqual(set(self.jobs), {"plan", "build", "sign", "deliver"})
        for name, job in self.jobs.items():
            self.assertEqual(field(job, "runs-on"), "ubuntu-24.04")
            self.assertIn("github.run_attempt == '1'", field(job, "if"))
            if name != "plan":
                self.assertIn("plan", field(job, "needs"))
            if "always()" in field(job, "if"):
                self.assertIn("needs.plan.result == 'success'", field(job, "if"))
                self.assertIn("!cancelled()", field(job, "if"))
        for action in re.findall(r"(?m)^ +(?:- )?uses: (.+)$", self.flow):
            self.assertRegex(action, r"^actions/[a-z-]+@[0-9a-f]{40}$")

    def test_credentials_are_confined_to_their_steps(self):
        plan, build, sign, deliver = (self.jobs[k] for k in ("plan", "build", "sign", "deliver"))
        for job in (plan, build):
            self.assertNotIn("environment:", job)
            self.assertNotIn("secrets", job)
        self.assertEqual(field(build, "permissions"), "contents: read")
        self.assertEqual(field(sign, "environment"), "firmware-signing")
        self.assertEqual(field(deliver, "environment"), "firmware-publication")
        self.assertEqual(field(deliver, "permissions"), "contents: read")
        self.assertIn("persist-credentials: false", step(deliver, "actions/checkout@"))
        allowed = [(sign, "cloud_sign.py probe", "FLEET_SIGNER_PEM"),
                   (sign, "cloud_sign.py seal", "FLEET_SIGNER_PEM"),
                   (sign, "vault_crypto.py decrypt unsigned", "VAULT_KEY"),
                   (deliver, "vault_crypto.py decrypt signed", "VAULT_KEY"),
                   (deliver, "actions/create-github-app-token@", "PUBLISHER_APP_KEY")]
        self.assertEqual(len(re.findall(r"\bsecrets\b", self.flow, re.I)), len(allowed))
        for job, command, secret in allowed:
            self.assertIn("${{ secrets." + secret + " }}", step(job, command))

    def test_only_the_reserved_encrypted_build_crosses_jobs(self):
        build, sign = self.jobs["build"], self.jobs["sign"]
        self.assertIn("needs.plan.outputs.build == 'true'", field(build, "if"))
        checkout = step(build, "actions/checkout@")
        self.assertIn("ref: ${{ needs.plan.outputs.source }}", checkout)
        self.assertIn("persist-credentials: false", checkout)
        self.assertEqual(self.flow.count("actions/upload-artifact@"), 1)
        self.assertLess(build.index("vault_crypto.py encrypt unsigned"), build.index("actions/upload-artifact@"))
        upload = field(step(build, "actions/upload-artifact@"), "with")
        self.assertEqual(field(upload, "path"), "${{ runner.temp }}/unsigned.enc")
        self.assertEqual(field(upload, "if-no-files-found"), "error")
        download = field(step(sign, "actions/download-artifact@"), "with")
        self.assertEqual(field(download, "name"), field(upload, "name"))
        self.assertEqual(field(download, "run-id"), "${{ needs.plan.outputs.run_id }}")
        self.assertEqual(field(download, "digest-mismatch"), "error")
        self.assertEqual(field(download, "path"), "${{ runner.temp }}/transfer")
        self.assertIn("transfer/unsigned.enc", step(sign, "cloud_vault.py checkpoint"))
        self.assertIn("archive.enc", step(sign, "cloud_vault.py store"))

    def test_validate_before_signing_and_authenticate_before_publication(self):
        sign, deliver = self.jobs["sign"], self.jobs["deliver"]
        for job in (sign, deliver):
            checkout = field(step(job, "actions/checkout@"), "with")
            self.assertEqual(field(checkout, "fetch-depth"), "0")
            self.assertNotIn("ref:", checkout)
        self.assertEqual(field(step(sign, "cloud_sign.py probe"), "if"), "inputs.channel == 'rehearse'")
        for command in ("cloud_vault.py checkpoint", "cloud_sign.py seal", "cloud_vault.py store"):
            self.assertIn("needs.plan.outputs.seal == 'true'", field(step(sign, command), "if"))
        order = [sign.index(command) for command in (
            "decrypt unsigned", "cloud_sign.py validate", "cloud_vault.py checkpoint",
            "cloud_sign.py seal", "cloud_sign.py verify", "encrypt signed", "cloud_vault.py store")]
        self.assertEqual(order, sorted(order))
        self.assertIn("inputs.channel != 'rehearse'", field(deliver, "if"))
        self.assertIn("needs.sign.result == 'success'", field(deliver, "if"))
        self.assertLess(deliver.index("cloud_sign.py verify"), deliver.index("actions/create-github-app-token@"))
        mint = field(step(deliver, "actions/create-github-app-token@"), "with")
        self.assertEqual(field(mint, "owner"), "mistaboom")
        self.assertEqual(field(mint, "repositories"), "mtg-tracker")
        self.assertEqual(re.findall(r"^permission-.+$", mint, re.M), ["permission-contents: write"])
        self.assertNotIn("skip-token-revoke", mint)
        # Verify mode checks the installation scope but cannot invoke the publisher.
        self.assertIn("1,1482924318", step(deliver, "installation/repositories"))
        self.assertEqual(field(step(deliver, "release_publish.py"), "if"), "needs.plan.outputs.publish == 'true'")

    def test_pull_requests_have_no_release_access(self):
        self.assertIn("pull_request:", field(workflow(WORKFLOWS / "tests.yml"), "on"))
        for path in WORKFLOWS.glob("*.y*ml"):
            flow = workflow(path)
            events = field(flow, "on")
            self.assertNotIn("pull_request_target", events)
            if "pull_request" in events:
                self.assertEqual(field(flow, "permissions"), "contents: read")
                self.assertNotRegex(field(flow, "jobs"), r"(?m)^ +(?:environment|permissions):|secrets[.\[]")


if __name__ == "__main__":
    unittest.main()
