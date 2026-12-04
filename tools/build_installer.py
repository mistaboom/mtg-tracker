#!/usr/bin/env python3
"""Stage only public static files. No serial access, signing or deployment."""
import argparse
import hashlib
import json
from pathlib import Path
import tempfile

import fw_factory
from fw_release import ROOT, require

SOURCE = ROOT / "installer"
BUNDLE = "esptool-js-0.7.1.js"
# Unmodified package/bundle.js from the official esptool-js 0.7.1 npm tarball.
BUNDLE_SHA256 = "d6a4b0b7c9b747a7370cfa976164a962f56332d5faa7c3b45cdb95a2a8b1d456"


def stage(folder, mode, build=None, assets=None, bundle=None):
    ui = {name: (SOURCE / name).read_bytes()
          for name in ("install.js", "style.css", "tracker.png", "d8.png", "notices.txt")}
    config = None
    notice = "Public firmware is not available yet. You can check your board below."
    label, choose = "Waiting for the first release", "Installation unavailable"
    if mode != "waiting":
        preview = mode == "preview"
        if not preview:
            ui[BUNDLE] = bundle.read_bytes()
            require(fw_factory.sha(ui[BUNDLE]) == BUNDLE_SHA256, "unexpected esptool-js bundle")
        ui["driver.js"] = (SOURCE / ("simulate.js" if preview else "serial.js")).read_bytes()
        package = folder / "package"
        plan = fw_factory.factory(build, assets, package, fixture=preview)
        version = plan["version"]
        path = f"releases/{version}"
        (folder / "releases").mkdir()
        package.rename(folder / path)
        package = folder / path
        config = dict(version=version, fixture=preview, manifest=f"./{path}/manifest.json",
                      sha256=fw_factory.sha((package / "manifest.json").read_bytes()),
                      # Only for comparison with the flasher stub's on-device digest.
                      deviceHashes={p["path"]: hashlib.md5((package / p["path"]).read_bytes()).hexdigest()
                                    for p in plan["builds"][0]["parts"]})
        label, choose, notice = f"Firmware release {version}", "Choose USB port", ""
        if preview:
            notice = "Local preview only. This uses a test release and a simulated port. Leave your board unplugged."
            label, choose = f"Test release {version}", "Choose sample port"
    ui["release.js"] = ("export default " + json.dumps(config) + ";\n").encode()
    # Keep the page and its scripts in sync across Pages caches.
    digest = hashlib.sha256()
    for name, data in sorted(ui.items()):
        digest.update(name.encode() + hashlib.sha256(data).digest())
    directory = "ui-" + digest.hexdigest()[:16]
    (folder / directory).mkdir()
    for name, data in ui.items():
        (folder / directory / name).write_bytes(data)
    page = (SOURCE / "index.html").read_text()
    for key, value in dict(UI=directory, HIDDEN="" if notice else "hidden", NOTICE=notice,
                           LABEL=label, CHOOSE=choose).items():
        page = page.replace("@" + key + "@", value)
    (folder / "index.html").write_text(page)
    (folder / ".nojekyll").touch()
    files = sorted(p for p in folder.rglob("*") if p.is_file())
    (folder / "SITE-SHA256SUMS").write_text("".join(
        f"{fw_factory.sha(p.read_bytes())}  {p.relative_to(folder)}\n" for p in files))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="mode", required=True)
    for mode, help_text in (("preview", "simulation only, permits trial fixtures"),
                            ("pages", "live writer, rejects the known trial signer"),
                            ("waiting", "public holding page without firmware or a writer")):
        cmd = commands.add_parser(mode, help=help_text)
        cmd.add_argument("--out", type=Path, required=True, help="fresh static site directory")
        if mode != "waiting":
            cmd.add_argument("--build", type=Path, required=True)
            cmd.add_argument("--assets", type=Path, required=True)
        if mode == "pages":
            cmd.add_argument("--bundle", type=Path, required=True, help=BUNDLE)
    args = vars(parser.parse_args())
    out = args.pop("out")
    require(not out.exists() and not out.is_symlink(), "choose a fresh site directory")
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        folder = Path(tmp) / "site"
        folder.mkdir()
        stage(folder, **args)
        folder.rename(out)
    print(f"Staged {args['mode']} at {out}")


if __name__ == "__main__":
    main()
