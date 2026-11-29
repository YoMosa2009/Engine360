#!/bin/bash
# Installs the Xbox 360 toolchain Engine360 uses, inside a WSL Debian distro, as root:
#   wsl.exe -d Debian -u root --exec bash /mnt/<drive>/<path>/Engine360/tools/setup_xbox360_wsl.sh
# (run it from PowerShell or cmd; Git Bash rewrites the /mnt path unless you set MSYS_NO_PATHCONV=1).
#
# - xsdk (https://github.com/xenosworks/xsdk): the open-source Xbox 360 SDK (newlib runtime, kernel/XAM imports,
#   Xenos GPU layer, xost shader compiler, elf2xex.py). Built from public reverse engineering; no Microsoft SDK.
#   Cloned to /root/xenon/xsdk at the commit Engine360 was tested with (XSDK_REF=master for the newest), with
#   Engine360's small patch engine/platform/xbox360/patches/xsdk-file-share-read.patch applied.
# - xsdk's cross compiler (GCC 15, binutils, newlib for powerpc-xsdk-elf), built by xsdk's own script into
#   /root/xsdk-gcc. This takes a while (30-90 minutes).
# - glslang (GLSL -> SPIR-V for the shader pipeline) and Python 3.
# Safe to re-run: finished steps are skipped. xsdk has no license file yet; read its README before redistributing.
set -euo pipefail
XSDK_REF=${XSDK_REF:-608c29f}
HERE=$(cd "$(dirname "$0")/.." && pwd)
X=/root/xenon

echo "== packages"
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq build-essential git curl ca-certificates xz-utils bzip2 patch make cmake ninja-build python3 \
    python3-pip bison flex texinfo libgmp-dev libmpfr-dev libmpc-dev zlib1g-dev pkg-config glslang-tools >/dev/null

echo "== xsdk ($XSDK_REF)"
mkdir -p "$X"
if [ ! -d "$X/xsdk/.git" ]; then git clone -q https://github.com/xenosworks/xsdk.git "$X/xsdk"; fi
cd "$X/xsdk"
if [ -n "$(git status --porcelain --untracked-files=no)" ]; then
  echo "xsdk has local changes; leaving the checkout as it is"
else
  git fetch -q origin && git checkout -q "$XSDK_REF"
fi
if git apply --check "$HERE/engine/platform/xbox360/patches/xsdk-file-share-read.patch" 2>/dev/null; then
  git apply "$HERE/engine/platform/xbox360/patches/xsdk-file-share-read.patch" && echo "applied xsdk-file-share-read.patch"
fi
echo "xsdk $(git rev-parse --short HEAD)"

echo "== cross compiler (/root/xsdk-gcc)"
if [ -x /root/xsdk-gcc/bin/powerpc-xsdk-elf-g++ ]; then echo "already built"
else JOBS=$(nproc) bash "$X/xsdk/tools/toolchain/build.sh"; fi
export PATH=/root/xsdk-gcc/bin:$PATH
powerpc-xsdk-elf-gcc --version | head -1

echo "== xsdk library"
make -C "$X/xsdk" -j"$(nproc)" build/libxsdk.a
echo "== done: build with  sh tools/build.sh xbox360 samples/hello360  (from Git Bash in the Engine360 folder)"
