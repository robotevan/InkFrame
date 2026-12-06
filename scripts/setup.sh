#!/usr/bin/env bash
set -euo pipefail

IDF_VERSION="${IDF_VERSION:-v5.4.1}"
IDF_PATH="${IDF_PATH:-$HOME/esp/esp-idf}"
REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OS="$(uname -s)"

echo "==> Setting up InkFrame dev environment ($OS)"

# 1. Check required host tools
missing=()
for cmd in git cmake ninja python3; do
    command -v "$cmd" >/dev/null 2>&1 || missing+=("$cmd")
done

if [ "${#missing[@]}" -gt 0 ]; then
    echo "Missing required tools: ${missing[*]}"
    if [ "$OS" = "Darwin" ]; then
        echo "Install with: brew install ${missing[*]} dfu-util libslirp"
    else
        echo "Install with your package manager (e.g., sudo apt install git cmake ninja-build python3 python3-venv dfu-util libslirp0 libgcrypt20 libglib2.0-0 libpixman-1-0)"
    fi
    exit 1
fi

if [ "$OS" = "Darwin" ]; then
    if ! brew list libslirp >/dev/null 2>&1; then
        echo "Note: ESP32-S3 QEMU on macOS requires libslirp."
        echo "Run: brew install libslirp dfu-util"
        exit 1
    fi
fi

# 2. Clone ESP-IDF if needed
if [ ! -d "$IDF_PATH" ]; then
    echo "==> Cloning ESP-IDF $IDF_VERSION into $IDF_PATH"
    mkdir -p "$(dirname "$IDF_PATH")"
    git clone --depth 1 --branch "$IDF_VERSION" --recursive --shallow-submodules \
        https://github.com/espressif/esp-idf.git "$IDF_PATH"
else
    echo "==> ESP-IDF already present at $IDF_PATH"
fi

# 3. Install ESP32-S3 toolchain + QEMU
echo "==> Installing ESP32-S3 toolchain"
"$IDF_PATH/install.sh" esp32s3

echo "==> Installing qemu-xtensa"
python3 "$IDF_PATH/tools/idf_tools.py" install qemu-xtensa

# 4. Python venv for tools/
echo "==> Setting up Python venv (.venv)"
if [ ! -d "$REPO_ROOT/.venv" ]; then
    python3 -m venv "$REPO_ROOT/.venv"
fi
"$REPO_ROOT/.venv/bin/pip" install -q -r "$REPO_ROOT/tools/requirements.txt"

# 5. Generate compile_commands.json for Neovim clangd
echo "==> Configuring firmware for esp32s3"
# shellcheck source=/dev/null
source "$IDF_PATH/export.sh" >/dev/null
cd "$REPO_ROOT/firmware"
idf.py set-target esp32s3
idf.py reconfigure

echo ""
echo "Setup complete! Try:"
echo "  make test   # run Python converter tests"
echo "  make qemu   # build & boot firmware in ESP32-S3 QEMU"
