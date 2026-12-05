#!/usr/bin/env bash
set -eo pipefail
python3 -m venv "$RUNNER_TEMP/venv"
"$RUNNER_TEMP/venv/bin/pip" install esptool==4.14.0 cryptography==44.0.3
echo "$RUNNER_TEMP/venv/bin" >> "$GITHUB_PATH"
