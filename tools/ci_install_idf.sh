#!/usr/bin/env bash
# Fresh Ubuntu 24.04 GitHub-hosted runner. Run before entering any signing
# or publishing step. Subsequent steps source "$RUNNER_TEMP/esp-idf/export.sh".
set -eo pipefail
idf="${RUNNER_TEMP:?}/esp-idf"
revision=b774170ff46c393eeb5e495ea37936038d3f4f4f

sudo apt-get update -qq
sudo apt-get install -y --no-install-recommends \
  build-essential git wget flex bison gperf python3 python3-pip python3-venv \
  cmake ninja-build ccache libffi-dev libssl-dev libusb-1.0-0
python3 -c 'import sys; assert sys.version_info[:2] in ((3, 12), (3, 13)), sys.version'

# Keep the version tag so idf.py can report the version. Check its object
# before loading any scripts or following submodules from the checkout.
git clone --quiet --depth 1 --branch v5.5.5 https://github.com/espressif/esp-idf.git "$idf"
test "$(git -C "$idf" rev-parse HEAD)" = "$revision"
git -C "$idf" submodule update --init --recursive --depth 1 --jobs 4
"$idf/install.sh" esp32s3
source "$idf/export.sh"
python -m pip install 'esptool==4.14.0' 'cryptography==44.0.3' \
  'idf-component-manager==2.5.2' 'PyYAML==6.0.3'
python -m pip check
test "$(idf.py --version)" = 'ESP-IDF v5.5.5'
