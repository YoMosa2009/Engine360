#!/bin/bash
# Installs Emscripten (the browser target's compiler) inside a WSL distro, as root:
#   wsl.exe -d Debian -u root --exec bash /mnt/<drive>/<path>/Engine360/tools/setup_browser_wsl.sh
# Installs emsdk to /opt/emsdk (the default E360_EMSDK). EMSDK_VERSION picks the release (default latest; Engine360 was
# tested with Emscripten 7.0.0). Safe to re-run.
set -euo pipefail
EMSDK_VERSION=${EMSDK_VERSION:-latest}
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq git python3 xz-utils make ca-certificates >/dev/null
if [ ! -d /opt/emsdk/.git ]; then git clone -q https://github.com/emscripten-core/emsdk.git /opt/emsdk; fi
cd /opt/emsdk
git pull -q --ff-only || true
./emsdk install "$EMSDK_VERSION"
./emsdk activate "$EMSDK_VERSION"
. ./emsdk_env.sh >/dev/null
emcc --version | head -1
echo "== done: build with  sh tools/build.sh browser samples/hello360"
