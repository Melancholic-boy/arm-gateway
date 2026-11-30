#!/usr/bin/env bash
set -euo pipefail
# 用厂商当前使用的原版 DTB 生成独立副本。GPIO 和 pinctrl 引用直接继承。
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
base=${1:?Usage: bash scripts/build-key-dtb.sh FACTORY_DTB}
old=/gpio_keys@0
key="$old/key1@1"
node=/gateway-sample-key
read -ra gpios <<< "$(fdtget -t x "$base" "$key" gpios)"
read -ra pinctrl <<< "$(fdtget -t x "$base" "$old" pinctrl-0)"
[[ ${gpios[1]} == 12 && ${gpios[2]} == 1 && $(fdtget -t x "$base" "$key" linux,code) == 72 ]]
mkdir -p "$root/artifacts"
test_dtb="$root/artifacts/imx6ull-gateway-key-test.dtb"
cp "$base" "$test_dtb"
fdtput -r "$test_dtb" "$key"
if [[ -z $(fdtget -l "$test_dtb" "$old") ]]; then
    fdtput -t s "$test_dtb" "$old" status disabled
fi
fdtput -c "$test_dtb" "$node"
fdtput -t s "$test_dtb" "$node" compatible gateway,sample-key
fdtput -t s "$test_dtb" "$node" pinctrl-names default
fdtput -t x "$test_dtb" "$node" pinctrl-0 "${pinctrl[@]}"
fdtput -t x "$test_dtb" "$node" gpios "${gpios[@]}"
printf '%s\n' "$test_dtb"
