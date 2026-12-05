"""Public content only. Call version_files on verified build_installer pages output.

The caller verifies the signed pair and complete factory package against the
private build before staging. This module checks the publication boundary and
renders the public links, status and checksums. It never copies a directory.
"""
import hashlib
import json
from pathlib import Path
import re

from font_sources import FAMILIES

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / "tools/distribution_data"
SOURCE = ROOT / "installer"
PAGES = "https://mistaboom.github.io/mtg-tracker/"
REPO = "https://github.com/mistaboom/mtg-tracker"
POLICY = "https://company.wizards.com/en/legal/fancontentpolicy"
FAN = ("MTG Tracker is free, unofficial fan content under the Wizards Fan Content Policy. "
       "Wizards of the Coast does not sponsor, approve or endorse it. "
       "Some game terms and names belong to Wizards of the Coast. © Wizards of the Coast LLC.")
BOARD = "Waveshare ESP32-S3-Touch-AMOLED-2.16"
WARNING = ("Factory installation has not been verified on hardware. "
           "It erases the entire board. Use only a new board whose data you can discard.")
BUNDLE = "esptool-js-0.7.1.js"
BUNDLE_SHA = "d6a4b0b7c9b747a7370cfa976164a962f56332d5faa7c3b45cdb95a2a8b1d456"
PARTS = ("bootloader.bin", "partition-table.bin", "tracker.bin", "ota_data_initial.bin", "tracker.manifest")
STATIC = {"install.js": "install.js", "style.css": "style.css", "tracker.png": "tracker.png",
          "d8.png": "d8.png", "notices.txt": "notices.txt", "driver.js": "serial.js"}


def _check(condition, message):
    if not condition:
        raise ValueError(message)


def _number(version):
    _check(type(version) is int and 0 < version < 2**32, "expected positive uint32 version")
    return str(version)


def _notices():
    intro = f"""MTG Tracker distribution notices

{FAN}
{POLICY}
The offline vocabulary uses Scryfall Oracle data and catalogs, https://scryfall.com/docs/api.

Hardware and firmware

MTG Tracker adapts Waveshare's 02_lvgl_demo_v9 example under Apache 2.0.
The tracker replaces the demo with its own interface, storage, networking and updates.
https://github.com/waveshareteam/ESP32-S3-Touch-AMOLED-2.16/tree/e8e5d132978b768cce18901602b89fdb318ad41a/examples/esp-idf/02_lvgl_demo_v9

Apache 2.0 also applies to the Waveshare board support and sensor drivers,
Espressif ESP-IDF 5.5.5 and device components where specified upstream,
and Mbed TLS (Apache option). The full license follows with the USB writer
credits. Individual libraries and assets have their own notices below.

The HTTPS trust bundle uses Mozilla CA data extracted by curl and packaged by
ESP-IDF. The certificate inputs and conversion tool are available at
https://github.com/espressif/esp-idf/tree/v5.5.5/components/mbedtls/esp_crt_bundle
See https://curl.se/docs/caextract.html and https://mozilla.org/MPL/2.0/.

Browser installer

esptool-js, including its bundled RAM flasher support
Copyright (c) 2023 Espressif Systems (Shanghai) Co. Ltd.
"""
    sections = [intro, (SOURCE / "notices.txt").read_text(),
                "Tracker bitmap fonts\n\n"
                "Each set is a subset of the credited source design, rasterized for the display "
                "with aligned digits. The bitmap sets retain the SIL Open Font License below."]
    for family, _, subset, _ in FAMILIES:
        license_file = ROOT / "assets/fonts" / f"OFL-{family.replace(' ', '')}.txt"
        sections.append(f"{subset}, based on {family}\n\n" + license_file.read_text())
    sections.append((DATA / "component-notices.txt").read_text())
    return ("\n\n".join(s.strip() for s in sections) + "\n").encode()


def _page(title, body):
    return f"""<!doctype html>
<html lang="en"><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>{title} · MTG Tracker</title>
<style>
body{{margin:0 auto;max-width:40rem;padding:clamp(1rem,6vw,4rem);font:1.1rem/1.6 system-ui,sans-serif;color:#192d2a;background:#f5f8f6;overflow-wrap:anywhere}}
h1{{font:700 2.4rem/1.15 Georgia,serif}}a{{color:#05634e;text-underline-offset:.2em}}
strong{{color:#653400}}footer{{margin-top:2rem;padding-top:1rem;border-top:1px solid #adbbb5;font-size:.9rem}}
</style></head><body><main><h1>{title}</h1>{body}</main>
<footer><a href="{REPO}/releases">MTG Tracker releases</a> · <a href="{PAGES}NOTICES.txt">Credits and licenses</a>
<p>{FAN}</p></footer></body></html>
""".encode()


def root_files() -> dict[str, bytes]:
    """Reviewed site root. Preserve any already promoted install/index.html."""
    readme = f"""# MTG Tracker installation site

[Install MTG Tracker]({PAGES}install/)

**{WARNING}**

This branch serves the installer. See the [project guide]({REPO}#readme),
[firmware releases]({REPO}/releases) and [distribution notices](NOTICES.txt).
"""
    return {
        ".nojekyll": b"",
        "README.md": readme.encode(),
        "NOTICES.txt": _notices(),
        "index.html": _page("MTG Tracker", f"""<p>Track counters, creature stats and abilities on a {BOARD}. Play works offline.</p>
<p><a href="./install/">Install MTG Tracker</a> on a new board.</p>
<p><strong>{WARNING}</strong></p>
<p>Already using a tracker? See <a href="./recovery/">updates, migration and recovery</a>.</p>"""),
        "install/index.html": _page("Install MTG Tracker", f"""<p>No installer is available yet.</p>
<p>For a new {BOARD}, you’ll need a USB-C data cable and desktop Chrome or Edge.</p>
<p><strong>{WARNING}</strong></p>
<p><a href="../recovery/">Help for existing trackers</a></p>"""),
        "recovery/index.html": _page("Keep your tracker data", """<p><strong>Stop before using the factory installer on an existing tracker.</strong> It erases games, settings and network information.</p>
<h2>Normal updates</h2>
<p>Hold KEY3. The version under Update in Settings is the one running now. Open <b>Settings → Update</b> to check once. GitHub needs Wi-Fi. A nearby paired tracker can supply its verified running version without a router. If wireless is off, turn it on in Power, save and return to Update.</p>
<p>Review the version and source on each receiving tracker. Choose <b>Download</b> or <b>Not now</b>. You can keep playing during a download. If a check fails, fix the connection and tap Check again.</p>
<p>When firmware is ready, finish any handoff and protect unsaved play. Choose Restart now or Next power-on. You can revisit Restart choices without wireless.</p>
<p>If there is no Update row, older signed builds may check on their own while online and idle. Connect to a 2.4 GHz network in Settings and check progress there. Use compatible firmware across the group for nearby updates.</p>
<p>An unsigned development build needs signed firmware over USB. Only if every bit of data is disposable, you can set it up as new with the current signed factory installer. This erases the entire board.</p>
<h2>Older trackers or interrupted installations</h2>
<p>If you need saved data, leave the board unchanged. Contact the person who set it up or the project maintainer for a data-preserving migration or recovery. They must check the layout and signing key and verify a private backup before writing. Never post a backup, password or pairing code publicly.</p>
<p>Maintainers can follow the <a href="https://github.com/mistaboom/mtg-tracker/blob/main/docs/firmware-releases.md">backup, migration and recovery guide</a>.</p>
<p>If a first installation stopped on a disposable new board, return to the same installer and follow its connection help. Retry only if you can lose everything on that board.</p>"""),
    }


def validation_pointer(version: int) -> bytes:
    v = _number(version)
    return _page("Install MTG Tracker", f"""<p>Only a validation build is available. There is no general installer yet.</p>
<p><strong>{WARNING}</strong></p>
<p>For the {BOARD} only. Use desktop Chrome or Edge and a USB-C data cable.</p>
<p><a href="../validation/{v}/">Open validation installer for firmware {v}</a></p>
<p><a href="../recovery/">Help for existing trackers</a></p>""")


def _sha(data):
    return hashlib.sha256(data).hexdigest()


def _sums(files):
    return "".join(f"{_sha(files[name])}  {name}\n" for name in sorted(files)).encode()


def _public_index(ui, v, validation):
    # Render from the reviewed template. No HTML from an archive is copied.
    label = f"Validation build {v}" if validation else f"Firmware release {v}"
    notice = ("Validation only. " if validation else "") + WARNING
    page = (SOURCE / "index.html").read_text()
    replacements = {
        "@UI@": ui, "@HIDDEN@": "", "@NOTICE@": notice, "@LABEL@": label, "@CHOOSE@": "Choose USB port",
        "<title>Install MTG Tracker</title>": f"<title>{label} · Install MTG Tracker</title>",
        "https://github.com/mistaboom/mtg-tracker/blob/main/docs/firmware-releases.md": "../../recovery/",
        f"./{ui}/notices.txt": "./NOTICES.txt",
        "</footer>": f"<p>{FAN}</p></footer>",
    }
    for old, new in replacements.items():
        _check(old in page, f"review installer template change near {old}")
        page = page.replace(old, new)
    return page.encode()


def version_files(site: Path, version: int, validation: bool) -> dict[str, bytes]:
    """Return the exact relative tree for validation/N/ or versions/N/."""
    v = _number(version)
    _check(type(validation) is bool, "expected explicit validation flag")
    site = Path(site)
    _check(site.is_dir() and not site.is_symlink(), "invalid staged site")
    entries = list(site.rglob("*"))
    _check(all(not p.is_symlink() and (p.is_dir() or p.is_file()) for p in entries),
           "symlink or special file in staged site")
    dirs = {p.relative_to(site).as_posix() for p in entries if p.is_dir()}
    ui_dirs = [d for d in dirs if re.fullmatch("ui-[a-f0-9]{16}", d)]
    _check(len(ui_dirs) == 1, "expected one installer UI")
    ui = ui_dirs[0]
    package = f"releases/{v}"
    _check(dirs == {ui, "releases", package}, "unexpected installer directory")
    names = {"index.html", ".nojekyll", "SITE-SHA256SUMS"}
    names.update(f"{ui}/{name}" for name in (*STATIC, BUNDLE, "release.js"))
    names.update(f"{package}/{name}" for name in (*PARTS, "manifest.json", "SHA256SUMS"))
    _check({p.relative_to(site).as_posix() for p in entries if p.is_file()} == names,
           "unexpected or missing installer files")
    files = {name: (site / name).read_bytes() for name in sorted(names)}
    sums = files.pop("SITE-SHA256SUMS")
    _check(_sums(files) == sums, "staged site checksum mismatch")
    _check(files.pop(".nojekyll") == b"", "unexpected .nojekyll content")
    for name, source in STATIC.items():
        _check(files[f"{ui}/{name}"] == (SOURCE / source).read_bytes(), f"unreviewed {name}")
    _check(_sha(files[f"{ui}/{BUNDLE}"]) == BUNDLE_SHA, "unapproved browser module")

    manifest = files[f"{package}/manifest.json"]
    plan = json.loads(manifest)
    _check(plan["fixture"] is False and plan["version"] == v, "wrong or fixture factory package")
    hashes = {p: hashlib.md5(files[f"{package}/{p}"]).hexdigest() for p in PARTS}
    config = dict(version=v, fixture=False, manifest=f"./{package}/manifest.json",
                  sha256=_sha(manifest), deviceHashes=hashes)
    _check(files[f"{ui}/release.js"] == ("export default " + json.dumps(config) + ";\n").encode(),
           "unexpected installer configuration")
    files["index.html"] = _public_index(ui, v, validation)
    files["NOTICES.txt"] = _notices()
    files["SITE-SHA256SUMS"] = _sums(files)
    return files
