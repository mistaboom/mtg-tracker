# Waveshare example source

The project adapts Waveshare’s `02_lvgl_demo_v9` for the ESP32-S3-Touch-AMOLED-2.16. The tracker replaces the original LVGL benchmark with its own interface and services. The board support package and LVGL version ranges are declared in `main/idf_component.yml`. ESP-IDF resolves them during configuration. The project’s `sdkconfig.defaults` selects the `esp32s3` target for this board. The local defaults omit the upstream scroll and transform demo switches, which LVGL 9.6 no longer recognizes.

The example files were copied from commit `e8e5d132978b768cce18901602b89fdb318ad41a`. The accompanying Apache License 2.0 is in [LICENSE](LICENSE). [Original example](https://github.com/waveshareteam/ESP32-S3-Touch-AMOLED-2.16/tree/e8e5d132978b768cce18901602b89fdb318ad41a/examples/esp-idf/02_lvgl_demo_v9)

Waveshare also provides examples for the power controller, motion sensor and audio input. The board resources include schematics, pin assignments and datasheets. [Other ESP-IDF examples](https://github.com/waveshareteam/ESP32-S3-Touch-AMOLED-2.16/tree/e8e5d132978b768cce18901602b89fdb318ad41a/examples/esp-idf) · [Board guide](https://docs.waveshare.com/ESP32-S3-Touch-AMOLED-2.16/ESP-IDF) · [Hardware resources](https://docs.waveshare.com/ESP32-S3-Touch-AMOLED-2.16/Resources-And-Documents)

[Waveshare board schematic (PDF)](https://files.waveshare.com/wiki/ESP32-S3-Touch-AMOLED-2.16/ESP32-S3-Touch-AMOLED-2.16-Schematic.pdf)

## Build on Debian

Open this folder in VS Code and run **ESP-IDF: Build Your Project** from the Command Palette. The project uses ESP-IDF v5.5.5 and the checked-in dependency lockfile.

To build from Bash, start in the project root and adjust the ESP-IDF path for your installation.

```bash
source ~/esp/esp-idf/export.sh
IDF_COMPONENT_CACHE_PATH="$HOME/.cache/mtg-tracker/components" idf.py -B "$HOME/.cache/mtg-tracker/build" build
```

For an older checkout with a local `sdkconfig`, review the [Wi-Fi configuration changes](docs/wifi-pairing.md#build-and-verification-notes) and [HTTPS certificate settings](docs/firmware-releases.md#public-https-releases). A fresh configuration picks them up from `sdkconfig.defaults`. Use a separate build directory and pass `-D SDKCONFIG=/absolute/path/to/new/sdkconfig` to keep an older build intact.

A successful build creates `lvgl_demo_v9.bin` in the selected build directory. Building is independent of the USB connection.

For the current OTA layout, follow [Signed firmware and USB provisioning](docs/firmware-releases.md) before programming a tracker. A legacy unit needs the one-time baseline with its rollback bootloader and signed metadata.
