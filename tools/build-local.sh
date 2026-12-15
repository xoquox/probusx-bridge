#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
# Werkzeuge und Downloads bleiben im Projekt. Keine fremden Projektumgebungen verwenden.
export PLATFORMIO_CORE_DIR="$PWD/.venv-build/platformio"
export PIP_CACHE_DIR="$PWD/.venv-build/pip-cache"
export PLATFORMIO_SETTING_ENABLE_TELEMETRY=no
export IDF_COMPONENT_MANAGER=0
if [[ ! -x .venv-build/bin/python ]]; then
  python3 -m venv .venv-build
fi
.venv-build/bin/python -m pip install -r tools/requirements-build.txt
if [[ "${1:-}" != --incremental ]]; then
  .venv-build/bin/python -m platformio run --project-dir firmware --target clean
fi
.venv-build/bin/python -m platformio run --project-dir firmware
.venv-build/bin/python firmware/tools/make_firmware.py
.venv-build/bin/python firmware/tools/verify_firmware.py
