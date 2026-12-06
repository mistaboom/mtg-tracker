# Publishing MTG Tracker firmware

The project owner can release from any computer through this repository. Normal releases need no local signing key, SDK, USB connection or second repository. Players can use [wireless updates or the new-board installer](../README.md).

## Publish a reviewed change

1. Push the reviewed commit to `main` and check [Firmware tests](https://github.com/mistaboom/mtg-tracker/actions/workflows/tests.yml) for that commit. A push runs tests only.
2. As the owner, open [Publish firmware](https://github.com/mistaboom/mtg-tracker/actions/workflows/release.yml). Choose **Run workflow** on **main**, leave **channel** at **publish**, and leave **version** and **retire_version** empty. With an authenticated GitHub CLI, run `bash tools/ship` from the checkout or use this command from anywhere.

   ```sh
   gh workflow run release.yml -R mistaboom/mtg-tracker --ref main -f channel=publish
   ```

3. Check the reserved source commit and version in the run. If planning stops because `main` advanced, review the new tip and dispatch again. Wait for the whole workflow to succeed, including the checks of the deployed installer. A visible release alone can mean publication is still in progress.

The workflow reserves the next number for a new revision, builds once, checks the inputs, signs the firmware and saves the exact signed package. It stages the numbered installer, verifies public files and release downloads, then switches the [installer entry point](https://mistaboom.github.io/mtg-tracker/install/). Preserve all older numbered directories and immutable releases. Correct a published mistake with a higher signed number.

The [publisher](../tools/release_publish.py) fills in the GitHub release title, description and link to that version’s installer automatically. No manual release text is needed. Keep player-facing changes in the README. Publication retries check the release description against the generated text.

## Resume or check a release

**Start a new workflow dispatch on current main for every retry.** GitHub's **Re-run jobs** repeats an old attempt and the workflow rejects it. Enter numbers as plain decimal digits without the `v` prefix. Check the newest [reservation](https://github.com/mistaboom/mtg-tracker/tree/firmware-vault) before choosing inputs.

| Situation | Workflow inputs and result |
| --- | --- |
| The newest release stopped after reservation | Choose `publish` and set `version` to its number. Leave `retire_version` blank. This resumes the original source even if `main` moved. On the same revision the defaults also resume it. |
| Signing, Pages or downloads failed | Resolve the reported problem. Allow time for Pages to deploy. Use the same retry above. The workflow checks existing content and resumes from the encrypted checkpoint or sealed package. Stop on conflicting bytes. |
| The original build appears lost | First retry with `version`. Before the durable checkpoint exists, recovery depends on the original run's encrypted artifact, which the workflow requests for 30 days. Check that run, the ledger, draft releases, tags and staged installer files. |
| The original build is irrecoverable | Only for the newest reservation with no checkpoint, signed package or publication, choose `publish` with **retire_version** set to the lost number and **version** blank. This permanently consumes that number and reserves a new one for current `main`. Review that commit first. |
| Check a sealed package | Choose `verify`, optionally with `version`. The default is the newest sealed package. Verification checks archived bytes and publisher App access without publishing. |
| Check the workflow before release | Choose `rehearse` with both number fields blank. It tests a disposable build and signer readiness without reserving a release, signing firmware or publishing. |

Never rebuild a reserved number, replace a tag, delete a conflicting archive or move Latest backward. If a retry stops on changed installer inputs, pins or notices, compare the reserved revision with the current release tools before proceeding.

## What to preserve

* **`main`** holds source, tools and the [workflow](../.github/workflows/release.yml). Review changes to privileged jobs, dependencies, trust keys and installer files. Keep ordinary builds isolated from signing and publication secrets.
* **`firmware-vault`** is an independent, append-only branch. Each numbered directory records the source in `reservation.json`. New releases retain encrypted original inputs in `unsigned.enc` and the signed package in `archive.enc`. A lost number carries `retired.json`. The public ledger starts at the already published v12. Publication retries apply to newer reservations. Keep the older history and original archives in the owner's private recovery bundle. Never push that bundle or merge its history into this repository.
* **`gh-pages`** serves the [browser installer](browser-installer.md#github-pages). Keep its root files in sync with the reviewed distribution templates. The first new version using manual updates can replace the exact previous recovery guide with the reviewed instructions in its staging commit. Any other unexpected root change stops publication. Retries require an exact match. Preserve the publisher App for branch-based Pages deployments.
* **Offline recovery** needs a trusted copy of the fleet public fingerprint, the encrypted P-256 signing key and access to its recovery password. Keep independent private backups of those records and the repository branches. A local backup of Git history does not contain GitHub environment settings or secret values.

The repository, workflow logs and downloadable artifacts are public. Keep decrypted archives, private build evidence, board data and secrets out of them. Encryption protects the package contents. Its kind, version and source revision are public. Anyone can encrypt to the public recipient, so verify the trusted reservation, fleet signature and exact source before using extracted files.

## Restore protected environments

Restrict both production environments to the `main` branch. Keep owner-only dispatch and separate jobs for building, signing and publication. Review who can change workflows on that branch. A workflow with access to an environment can use its secrets.

| Environment | Secrets |
| --- | --- |
| `firmware-signing` | `FLEET_SIGNER_PEM` and `VAULT_KEY` |
| `firmware-publication` | `PUBLISHER_APP_KEY` and `VAULT_KEY` |

GitHub shows secret names and dates. It does not return their values. If restoration is needed, work on a trusted machine using a reviewed checkout. Keep tracing off and supply values directly to the protected environment through secure input, such as standard input to `gh secret set NAME --repo mistaboom/mtg-tracker --env ENVIRONMENT`. Never put secrets in command arguments, history, chat, issue text or logs. Avoid overwriting working secrets during a backup test.

1. Unlock the owner's encrypted P-256 backup privately. Check its public key against the independently trusted [fleet fingerprint](firmware-releases.md#trust-and-release-assets) and `main/fw_public.pem`. Existing trackers require that same identity. The signing job accepts the unencrypted PEM as `FLEET_SIGNER_PEM`.
2. Use [vault_crypto.derive_key](../tools/vault_crypto.py) on those PEM bytes to reproduce the hex X25519 private key. Check that `vault_crypto.public_key(value)` matches `tools/vault_public.txt`. Restore that same hex value as `VAULT_KEY` in both environments. Keep it private even though it cannot sign firmware.
3. For a lost publisher credential, generate a replacement private key for the existing GitHub App. Keep the installation scoped to this repository with Contents write and Metadata read. Restore the App PEM as `PUBLISHER_APP_KEY`. Check replacement access before revoking an old working key. App key rotation leaves tracker trust unchanged.
4. Run `rehearse` on current `main` to check the signer. Run `verify` on a known archive to check recovery and publisher App access.

## Recover a signed package locally

For routine verification, use **verify** above. For a private recovery that needs the actual build, use a trusted full checkout, the Python dependencies in [controller_python.sh](../tools/controller_python.sh), and a private working directory outside the checkout. Fetch `firmware-vault` and read the exact source SHA from the selected reservation. Confirm it against your independent release record. Use a reviewed version of the verification tools compatible with that release's pinned inputs.

Set `N` to the decimal version, `SOURCE` to its full lowercase commit, `D` to a fresh private directory and `BACKUP` to the encrypted fleet PEM backup. Check the trusted signing fingerprint first. Run the following from the repository root in a private Bash terminal. OpenSSL prompts for the recovery password. The Python process derives the archive key in memory and supplies it only to the decrypt command.

```bash
(
  set -eC
  set +x
  umask 077
  git fetch origin refs/heads/firmware-vault:refs/remotes/origin/firmware-vault
  git cat-file blob "origin/firmware-vault:${N:?}/archive.enc" > "${D:?}/archive.enc"
  PYTHONPATH=tools python - "${BACKUP:?}" "$N" "${SOURCE:?}" "$D" <<'PY'
import os, subprocess, sys
from pathlib import Path
import vault_crypto

backup, version, source, directory = sys.argv[1:]
root = Path(directory)
with open("/dev/tty", "rb") as tty:
    pem = subprocess.check_output(["openssl", "pkey", "-in", backup], stdin=tty)
key = vault_crypto.derive_key(pem)
subprocess.run([sys.executable, "tools/vault_crypto.py", "decrypt", "signed", version,
                source, root / "archive.enc", root / "signed"],
               env=dict(os.environ, VAULT_KEY=key), check=True)
PY
  python tools/cloud_sign.py verify "$N" "$SOURCE" "$D/signed" "$D/archive"
)
```

Stop on any failure. Only after verification succeeds, use `archive/assets` for the exact signed pair and `archive/build` for the corresponding build. Protect the private output and remove temporary copies when finished. These commands do not access a board. See [data-preserving recovery](firmware-releases.md) before any USB operation.
