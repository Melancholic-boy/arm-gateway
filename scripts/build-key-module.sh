#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
kernel=${1:?Usage: bash scripts/build-key-module.sh MATCHING_KERNEL_BUILD CROSS_COMPILE_PREFIX}
cross=${2:?Supply the vendor ARM compiler prefix}
if [[ ! -s "$kernel/Module.symvers" ]]; then
    printf 'Build the matching kernel first to produce Module.symvers.\n' >&2
    exit 1
fi
# Kbuild treats spaces in M= as separate arguments.
work=$(mktemp -d /tmp/gateway-key0.XXXXXX)
trap 'rm -rf -- "$work"' EXIT
cp "$root/kernel/key0/"{Kbuild,gateway_sample_key.c} "$work/"
make -C "$kernel" ARCH=arm CROSS_COMPILE="$cross" M="$work" modules
mkdir -p "$root/artifacts"
cp "$work/gateway_sample_key.ko" "$root/artifacts/"
