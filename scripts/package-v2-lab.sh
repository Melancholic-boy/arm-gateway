#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
out="$root/artifacts"
name=gateway-v2-lab
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT

# Assemble the tested board artifacts after build-gateway-arm.sh.
tar -xzf "$out/gateway-v2-arm.tar.gz" -C "$work"
mv "$work/gateway-v2-arm" "$work/$name"
cd "$work/$name"
sha256sum -c SHA256SUMS

# Check the exact KEY0 module and DTB used in the physical board test.
(cd "$out" && sha256sum -c "$root/kernel/key0/SHA256SUMS")

mkdir -p key0 windows
cp "$out/"{gateway_sample_key.ko,imx6ull-gateway-key-test.dtb} key0/
cp "$root/config/gateway-key0-demo.json" config/
cp "$root/tools/rtu_rs232_slave.ps1" windows/
cp "$root/README.md" README.md
revision=$(git -C "$root" rev-parse --verify HEAD 2>/dev/null || printf 'source snapshot')
printf 'Source checkout at packaging: %s\n' "$revision" > RELEASE.txt
printf '%s\n' 'Target: ATK-IMX6ULL ALPHA, armv7l; KEY0 module for Linux 4.1.15-ge48931b1' \
    'Demo: Windows Modbus RTU simulator over RS232; Mosquitto on board loopback' >> RELEASE.txt

find . -type f ! -name SHA256SUMS -print0 | sort -z | xargs -0 sha256sum > SHA256SUMS
tar -C "$work" -czf "$out/$name.tar.gz" "$name"
(cd "$out" && sha256sum "$name.tar.gz" > "$name.tar.gz.sha256")
printf 'Release bundle: %s/%s.tar.gz\n' "$out" "$name"
