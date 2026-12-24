#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
#
# Build a QEMU test image.
#
#   EDK2_DIR=<edk2> QemuTestPkg/Scripts/build.sh [DSC]
#
# DSC       default: QemuTestPkg/Extras.dsc
# EDK2_DIR  a checkout of EDK2_COMMIT.  When it does not exist it is fetched,
#           with only the submodules this image needs.
# For a platform in another repository, also:
#   WORKSPACE_DIR  that repository (Build/ and Conf/ go there)
#   TEST_PACKAGES  its PACKAGES_PATH, after WORKSPACE_DIR and before EDK2
#   PREPARE_EDK2   a command that patches EDK2, run with its path
#   PREPARE_TOOLS  a command that patches Conf/tools_def.txt, run with its path
#                  and the major version of gcc
#   FIRMWARE_VER   the version it shows
#
set -euo pipefail

EDK2_URL=https://github.com/tianocore/edk2
EDK2_COMMIT=b7a715f7c03c45c6b4575bf88596bfd79658b8ce   # edk2-stable202602, as edk2-rk3576 has it

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
export WORKSPACE="${WORKSPACE_DIR:-$HERE}"
DSC="${1:-QemuTestPkg/Extras.dsc}"
EDK2="${EDK2_DIR:?set EDK2_DIR to an EDK2 checkout, or to where it is to go}"

if [ ! -f "$EDK2/edksetup.sh" ]; then
    git init -q "$EDK2"
    git -C "$EDK2" fetch -q --depth=1 "$EDK2_URL" "$EDK2_COMMIT"
    git -C "$EDK2" checkout -q --detach "$EDK2_COMMIT"
fi
git -C "$EDK2" submodule -q update --init --depth=1 \
    MdeModulePkg/Library/BrotliCustomDecompressLib/brotli \
    BaseTools/Source/C/BrotliCompress/brotli \
    MdePkg/Library/MipiSysTLib/mipisyst \
    MdePkg/Library/BaseFdtLib/libfdt
# These packages name include folders inside submodules that are not fetched:
# they have to exist, nothing in them is used.
for package in CryptoPkg SecurityPkg; do
    tr -d '\r' <"$EDK2/$package/$package.dec" |
        sed -n 's/^  \([A-Za-z]*\/.*\/\(openssl\|mbedtls\|libspdm\)\(\/.*\)*\)$/\1/p' |
        while read -r folder; do mkdir -p "$EDK2/$package/$folder"; done
done
EDK2="$(cd "$EDK2" && pwd)"
if [ -n "${PREPARE_EDK2:-}" ]; then
    $PREPARE_EDK2 "$EDK2"
fi

if [ ! -x "$EDK2/BaseTools/Source/C/bin/GenFv" ]; then
    make -C "$EDK2/BaseTools" -j"$(nproc)" >/dev/null
fi

export CONF_PATH="$WORKSPACE/Conf" EDK_TOOLS_PATH="$EDK2/BaseTools"
export PYTHONPATH="$EDK2/BaseTools/Source/Python"
export PACKAGES_PATH="$WORKSPACE:${TEST_PACKAGES:+$TEST_PACKAGES:}$EDK2:$HERE"
export PATH="$EDK2/BaseTools/BinWrappers/PosixLike:$EDK2/BaseTools/Source/C/bin:$PATH"
mkdir -p "$CONF_PATH"
for name in tools_def build_rule target; do
    cp "$EDK2/BaseTools/Conf/$name.template" "$CONF_PATH/$name.txt"
done
if [ -n "${PREPARE_TOOLS:-}" ]; then
    $PREPARE_TOOLS "$CONF_PATH/tools_def.txt" "$(gcc -dumpversion | cut -d. -f1)"
fi

export GCC5_AARCH64_PREFIX= GCC_AARCH64_PREFIX=
if [ "$(uname -m)" != aarch64 ]; then
    export GCC5_AARCH64_PREFIX=aarch64-linux-gnu- GCC_AARCH64_PREFIX=aarch64-linux-gnu-
fi

# DEBUG: every assert is there, and more is checked than in a release image.
build -s -n "$(nproc)" -a AARCH64 -t GCC -b DEBUG -p "$DSC" \
    -D NETWORK_ENABLE=FALSE -D TTY_TERMINAL=TRUE -D FIRMWARE_VER="${FIRMWARE_VER:-qemu-test}"
