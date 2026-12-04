"""Offline first-install package. Only safe with a full chip erase on a new board."""
import hashlib
import json

from cryptography.hazmat.primitives import serialization
from esptool.cmds import FLASH_MODES
from esptool.targets.esp32s3 import ESP32S3ROM

import fw_release as release
from fw_release import require
from fw_usb import CURRENT, EMPTY, SECTOR, TABLE, check_map

# SHA-256 of the trial SubjectPublicKeyInfo, independent of PEM line wrapping.
TRIAL_SHA256 = "2de8d1e34ff959dec3ea28f3e5c16576e1772242918ede706687b50d8b9160b8"
IDF_FILES = {
    "bootloader": "bootloader/bootloader.bin",
    "partition-table": "partition_table/partition-table.bin",
    "app": "lvgl_demo_v9.bin",
    "otadata": "ota_data_initial.bin",
}


def sha(data):
    return hashlib.sha256(data).hexdigest()


def flash_plan(build):
    """Cross-check IDF's flash command, both configs and the exact USB layout."""
    configs = release.check_build(build)
    args = json.loads((build / "flasher_args.json").read_text())
    settings = args["flash_settings"]
    require(args["extra_esptool_args"]["chip"] == "esp32s3", "expected ESP32-S3 flash command")
    flags = args["write_flash_args"]
    require(len(flags) == 6 and dict(zip(flags[::2], flags[1::2])) ==
            {"--" + key: value for key, value in settings.items()}, "inconsistent flash arguments")
    for cfg in configs:
        require(cfg["IDF_TARGET"] == "esp32s3" and not cfg["SECURE_BOOT"]
                and not cfg["SECURE_FLASH_ENC_ENABLED"] and not cfg["BOOTLOADER_APP_ANTI_ROLLBACK"],
                "expected plain ESP32-S3 images without eFuse changes")
        require(settings == dict(flash_mode=cfg["ESPTOOLPY_FLASHMODE"],
                                 flash_size=cfg["ESPTOOLPY_FLASHSIZE"],
                                 flash_freq=cfg["ESPTOOLPY_FLASHFREQ"]),
                "flash settings disagree with SDK configuration")
        require(cfg["BOOTLOADER_OFFSET_IN_FLASH"] == ESP32S3ROM.BOOTLOADER_FLASH_OFFSET
                and cfg["PARTITION_TABLE_OFFSET"] == TABLE, "unexpected configured boot or table offset")

    files = {}
    offsets = {}
    for role, path in IDF_FILES.items():
        item = args[role]
        require(item["file"] == path and item["encrypted"] in ("false", False),
                f"unexpected IDF file or encryption for {role}")
        files[item["offset"]] = path
        offsets[role] = int(item["offset"], 0)
    require(files == args["flash_files"] and len(files) == len(IDF_FILES),
            "unexpected IDF flash files or offsets")
    table = (build / IDF_FILES["partition-table"]).read_bytes()
    layout = check_map(table, CURRENT)
    require(offsets == {"bootloader": ESP32S3ROM.BOOTLOADER_FLASH_OFFSET, "partition-table": TABLE,
                        "app": layout["ota_0"][2], "otadata": layout["otadata"][2]},
            "flash command disagrees with validated layout")
    return settings, offsets, table, layout


def package(build, assets, fixture):
    """Derive every output byte from trusted inputs, including during verification."""
    der = release.public_key().public_bytes(serialization.Encoding.DER,
                                            serialization.PublicFormat.SubjectPublicKeyInfo)
    require(fixture or sha(der) != TRIAL_SHA256, "trial key is for --fixture only")
    app, signed, version = release.assets(assets)
    settings, offsets, table, layout = flash_plan(build)
    require((build / IDF_FILES["app"]).read_bytes() == app, "OTA app differs from the build")
    boot = (build / IDF_FILES["bootloader"]).read_bytes()
    release.check_esp(boot)
    require(boot[32] == 0x50 and len(boot) <= offsets["partition-table"] - offsets["bootloader"],
            "expected IDF bootloader descriptor and room before the partition table")

    # Like esptool merge_bin, ensure the ROM header carries the *effective* settings.
    # Only accept already matching IDF images. Never patch bytes after signing.
    mode, freq = settings["flash_mode"], settings["flash_freq"]
    require(mode in ("dio", "dout") and freq in ESP32S3ROM.FLASH_FREQUENCY,
            "unsupported S3 ROM flash mode or frequency")
    header = bytes((FLASH_MODES[mode], ESP32S3ROM.FLASH_SIZES[settings["flash_size"]]
                    | ESP32S3ROM.FLASH_FREQUENCY[freq]))
    require(boot[2:4] == app[2:4] == header, "rebuild with matching flash headers")

    # With no factory partition IDF boots ota_0 from erased otadata and initializes
    # its first VALID record. A full erase also invalidates any previous slot-1 seal.
    initial = (build / IDF_FILES["otadata"]).read_bytes()
    require(len(initial) == layout["otadata"][3] and initial == EMPTY * 2, "expected erased otadata")
    require(len(signed) <= SECTOR and layout["fw_meta"][3] == 2 * SECTOR, "invalid seal sectors")
    files = {}
    parts = []
    for path, offset, data in (
        ("bootloader.bin", offsets["bootloader"], boot),
        ("partition-table.bin", offsets["partition-table"], table),
        (release.IMAGE, offsets["app"], app),
        ("ota_data_initial.bin", offsets["otadata"], initial),
        (release.MANIFEST, layout["fw_meta"][2], signed),
    ):
        files[path] = data
        parts.append(dict(path=path, offset=offset, size=len(data), sha256=sha(data)))
    manifest = dict(name="MTG Tracker", version=str(version), fixture=fixture,
                    flash_settings=settings, new_install_prompt_erase=False,
                    new_install_improv_wait_time=0, builds=[dict(chipFamily="ESP32-S3", parts=parts)])
    files["manifest.json"] = (json.dumps(manifest, indent=2) + "\n").encode()
    files["SHA256SUMS"] = "".join(f"{sha(data)}  {name}\n" for name, data in files.items()).encode()
    return manifest, files


def check_files(out, manifest, files):
    require({path.name for path in out.iterdir()} == set(files), "unexpected factory directory contents")
    for name, data in files.items():
        path = out / name
        require(not path.is_symlink() and path.is_file() and path.read_bytes() == data,
                f"factory file mismatch: {name}")
    label = "TEST FIXTURE ONLY" if manifest["fixture"] else "factory"
    print(f"Verified {label} release {manifest['version']} at {out}")
    return manifest


def verify_factory(build, assets, out, fixture=False):
    return check_files(out, *package(build, assets, fixture))


def factory(build, assets, out, fixture=False):
    manifest, files = package(build, assets, fixture)
    out.mkdir(parents=True, exist_ok=False)
    for name, data in files.items():
        with (out / name).open("xb") as stream:
            stream.write(data)
    return check_files(out, manifest, files)
