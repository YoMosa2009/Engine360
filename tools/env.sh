# Engine360 toolchain locations, sourced by tools/build.sh and tools/test_all.sh.
# Defaults point inside this folder (toolchain/, git-ignored) and to the standard WSL install paths that
# tools/setup_xbox360_wsl.sh and tools/setup_browser_wsl.sh create. To use copies elsewhere, either export the
# variables below or put them in tools/local.env (git-ignored; one VAR=value per line, see tools/local.env.example).
# Not exported on purpose: Git Bash rewrites /paths in variables it passes to native Windows programs, which would
# break the WSL paths; each script sources this file itself.
_E360_ROOT=${ENGINE_ROOT:-${ROOT:-$(cd "$(dirname "$0")/.." 2>/dev/null && pwd)}}  # set by build.sh / test_all.sh
if [ -f "$_E360_ROOT/tools/local.env" ]; then
  while IFS='=' read -r _k _v; do
    case "$_k" in ''|\#*) continue ;; esac
    eval "[ -n \"\${$_k:-}\" ] || $_k=\"\$_v\""  # a variable already set wins over the file
  done < "$_E360_ROOT/tools/local.env"
fi
E360_W64DEVKIT=${E360_W64DEVKIT:-$_E360_ROOT/toolchain/w64devkit}   # Windows GCC (pc, pc-d3d11)
E360_XENIA=${E360_XENIA:-$_E360_ROOT/toolchain/xenia/xenia_canary.exe}  # Xbox 360 emulator (tests)
E360_WSL_DISTRO=${E360_WSL_DISTRO:-Debian}                            # WSL distro with xsdk / emsdk
E360_EMSDK=${E360_EMSDK:-/opt/emsdk}                                  # emsdk inside that distro
