#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
sdk=${GATEWAY_SDK_ROOT:-/home/lanzhu/toolchains/bootlin/armv7-eabihf--musl--stable-2026.08-1}
cross="$sdk/bin/arm-buildroot-linux-musleabihf-"
build="$root/build/v2-arm"
package="$root/artifacts/gateway-v2-arm"
programs=(gateway_service gateway_rtu_read_once gateway_receiver gateway_upload gateway_outbox)

cmake -S "$root" -B "$build" \
    -DCMAKE_TOOLCHAIN_FILE="$root/cmake/arm-cortex-a7-musl.cmake" \
    -DGATEWAY_SDK_ROOT="$sdk" -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBUILD_TESTING=OFF
cmake --build "$build" --parallel "${JOBS:-2}" --target "${programs[@]}"
bash "$root/scripts/build-arm-test-broker.sh"
mkdir -p "$package/config" "$package/tools" "$package/licenses"
for program in "${programs[@]}"; do
    "${cross}strip" -o "$package/$program" "$build/$program"
done
"${cross}strip" -o "$package/mosquitto" "$root/build/arm-test-broker/mosquitto"
for program in "${programs[@]}" mosquitto; do
    elf=$("${cross}readelf" -h -l -d "$package/$program")
    if [[ $elf != *"hard-float ABI"* || $elf == *INTERP* || $elf == *NEEDED* ]]; then
        printf 'Expected static ARM hard-float executable: %s\n' "$program" >&2
        exit 1
    fi
done
cp "$root/config/"{gateway-v2.json,mosquitto-local.conf} "$package/config/"
cp "$root/tools/"{modbus_device_sim.py,gateway_status.py} "$root/tests/check_v2.py" "$package/tools/"
cp "$root/build/arm-test-broker/"{epl-v20,edl-v10} "$package/licenses/"
(
    cd "$package"
    sha256sum "${programs[@]}" mosquitto config/* tools/* licenses/* > SHA256SUMS
)
tar -C "$root/artifacts" -czf "$package.tar.gz" \
    "${programs[@]/#/gateway-v2-arm/}" gateway-v2-arm/{mosquitto,SHA256SUMS,config,tools,licenses}
printf 'Package: %s.tar.gz\n' "$package"
