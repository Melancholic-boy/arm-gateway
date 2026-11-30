#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
sdk=${GATEWAY_SDK_ROOT:-/home/lanzhu/toolchains/bootlin/armv7-eabihf--musl--stable-2026.08-1}
cross="$sdk/bin/arm-buildroot-linux-musleabihf-"
archive="$root/build/arm-deps/downloads/mosquitto-2.0.22.tar.gz"
# 复用已经下载的同版本官方源码，避免客户端和 Broker 来自不同构建基线。
printf '%s  %s\n' 2f752589ef7db40260b633fbdb536e9a04b446a315138d64a7ff3c14e2de6b68 "$archive" | sha256sum -c -
work=$(mktemp -d /tmp/gateway-test-broker.XXXXXX)
trap 'rm -rf -- "$work"' EXIT
tar -xzf "$archive" -C "$work"
make -C "$work/mosquitto-2.0.22/src" -j"${JOBS:-2}" \
    CC="${cross}gcc" CFLAGS='-O2 -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -pthread' \
    LDFLAGS='-static -pthread' WITH_TLS=no WITH_TLS_PSK=no WITH_CJSON=no \
    WITH_SRV=no WITH_SYSTEMD=no WITH_WEBSOCKETS=no WITH_DOCS=no
mkdir -p "$root/build/arm-test-broker"
cp "$work/mosquitto-2.0.22/src/mosquitto" "$root/build/arm-test-broker/"
cp "$work/mosquitto-2.0.22/epl-v20" "$work/mosquitto-2.0.22/edl-v10" "$root/build/arm-test-broker/"
"${cross}readelf" -h -l -d -A "$root/build/arm-test-broker/mosquitto" > "$root/build/arm-test-broker/mosquitto.elf.txt"
if grep -Eq 'INTERP|\(NEEDED\)' "$root/build/arm-test-broker/mosquitto.elf.txt"; then
    printf 'Broker must be fully static\n' >&2
    exit 1
fi
file "$root/build/arm-test-broker/mosquitto"
