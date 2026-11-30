#!/usr/bin/env bash
set -euo pipefail

project_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
sdk=${GATEWAY_SDK_ROOT:-/home/lanzhu/toolchains/bootlin/armv7-eabihf--musl--stable-2026.08-1}
cross="$sdk/bin/arm-buildroot-linux-musleabihf-"
output="$project_root/build/arm-deps"
downloads="$output/downloads"
# Autoconf 不支持带空格的源码路径；在 WSL /tmp 编译后复制交付产物。
work=$(mktemp -d /tmp/gateway-arm-deps.XXXXXX)
trap 'rm -rf -- "$work"' EXIT
prefix="$work/install"
jobs=${JOBS:-2}
arm_flags='-O2 -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -pthread'
mkdir -p "$downloads" "$work/src" "$prefix/lib" "$prefix/include/nlohmann"

# 下载固定版本并校验上游公布的摘要。缓存可供以后离线重编。
fetch() {
    local url=$1 name=$2 algorithm=$3 digest=$4
    if [ ! -f "$downloads/$name" ]; then
        curl --fail --location --connect-timeout 20 --max-time 180 --retry 2 \
            "$url" -o "$downloads/$name.part"
        mv -- "$downloads/$name.part" "$downloads/$name"
    fi
    python3 - "$downloads/$name" "$algorithm" "$digest" <<'PY'
import hashlib, pathlib, sys
path, algorithm, expected = sys.argv[1:]
actual = hashlib.new(algorithm, pathlib.Path(path).read_bytes()).hexdigest()
if actual != expected:
    raise SystemExit(f'Checksum mismatch: {path}\nexpected {expected}\nactual   {actual}')
print(f'CHECKSUM OK: {pathlib.Path(path).name}')
PY
}

fetch https://github.com/stephane/libmodbus/releases/download/v3.1.12/libmodbus-3.1.12.tar.gz \
    libmodbus-3.1.12.tar.gz sha256 2f4d4191cd196c1fba131daec03b621db75129d8255c832fc66b259d9fc46e7b
fetch https://sqlite.org/2026/sqlite-amalgamation-3540100.zip \
    sqlite-amalgamation-3540100.zip sha3_256 92281c86e2957f9b9305890f9ac04204caa7b677cc868dc326d942689df28e30
fetch https://mosquitto.org/files/source/mosquitto-2.0.22.tar.gz \
    mosquitto-2.0.22.tar.gz sha256 2f752589ef7db40260b633fbdb536e9a04b446a315138d64a7ff3c14e2de6b68
fetch https://raw.githubusercontent.com/nlohmann/json/v3.11.3/single_include/nlohmann/json.hpp \
    json-3.11.3.hpp sha256 9bea4c8066ef4a1c206b2be5a36302f8926f7fdc6087af5d20b417d0cf103ea6

tar -xzf "$downloads/libmodbus-3.1.12.tar.gz" -C "$work/src"
tar -xzf "$downloads/mosquitto-2.0.22.tar.gz" -C "$work/src"
python3 - "$downloads/sqlite-amalgamation-3540100.zip" "$work/src" <<'PY'
import sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as archive:
    archive.extractall(sys.argv[2])
PY

# Autoconf: build 是运行编译器的电脑，host 是生成的库将运行的平台。
mkdir -p "$work/modbus-build"
(
    cd "$work/modbus-build"
    CC="${cross}gcc" AR="${cross}ar" RANLIB="${cross}ranlib" CFLAGS="$arm_flags" \
        "$work/src/libmodbus-3.1.12/configure" \
        --build="$(gcc -dumpmachine)" --host=arm-buildroot-linux-musleabihf \
        --prefix="$prefix" --disable-shared --enable-static --disable-tests
    make -j"$jobs" CFLAGS="$arm_flags"
    make install
)

# SQLite amalgamation = 官方将实现合并为 sqlite3.c，直接生成静态库即可。
sqlite_src="$work/src/sqlite-amalgamation-3540100"
"${cross}gcc" $arm_flags -DSQLITE_THREADSAFE=1 -DSQLITE_OMIT_LOAD_EXTENSION \
    -c "$sqlite_src/sqlite3.c" -o "$work/sqlite3.o"
"${cross}ar" rcs "$prefix/lib/libsqlite3.a" "$work/sqlite3.o"
cp "$sqlite_src/sqlite3.h" "$sqlite_src/sqlite3ext.h" "$prefix/include/"

# 只构建 MQTT C 客户端库；不构建 Broker/命令行客户端，不引入 TLS/OpenSSL。
# 现有教学程序只连接回环 Broker；以后接入远端需单独补 TLS 与认证。
make -C "$work/src/mosquitto-2.0.22/lib" -j"$jobs" \
    CC="${cross}gcc" AR="${cross}ar" CFLAGS="$arm_flags" \
    WITH_TLS=no WITH_TLS_PSK=no WITH_SRV=no WITH_CJSON=no WITH_THREADING=yes \
    WITH_SHARED_LIBRARIES=no WITH_STATIC_LIBRARIES=yes
cp "$work/src/mosquitto-2.0.22/lib/libmosquitto.a" "$prefix/lib/"
cp "$work/src/mosquitto-2.0.22/include/mosquitto.h" "$prefix/include/"
cp "$downloads/json-3.11.3.hpp" "$prefix/include/nlohmann/json.hpp"

{
    printf 'libmodbus 3.1.12\nSQLite 3.54.1 (THREADSAFE=1, OMIT_LOAD_EXTENSION)\n'
    printf 'libmosquitto 2.0.22 (static, threads, no TLS/SRV)\nnlohmann_json 3.11.3\n'
    "${cross}gcc" --version | head -n 1
    printf 'CFLAGS: %s\n' "$arm_flags"
    sha256sum "$downloads"/*.tar.gz "$downloads"/*.zip "$downloads"/*.hpp
} > "$prefix/DEPENDENCIES.txt"
mkdir -p "$output/install/include" "$output/install/lib"
cp -R "$prefix/include/." "$output/install/include/"
cp "$prefix/lib/"*.a "$output/install/lib/"
cp "$prefix/DEPENDENCIES.txt" "$output/install/"
# 不复制包含临时路径的 .la/.pc；CMake 显式导入最终安装目录中的 .a。
printf '\nARM dependencies installed: %s\n' "$output/install"
