# 本项目已验证的静态 ARM 应用构建配置。
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR arm)

if(DEFINED ENV{GATEWAY_SDK_ROOT} AND NOT "$ENV{GATEWAY_SDK_ROOT}" STREQUAL "")
    set(_gateway_sdk_default "$ENV{GATEWAY_SDK_ROOT}")
else()
    set(_gateway_sdk_default "/home/lanzhu/toolchains/bootlin/armv7-eabihf--musl--stable-2026.08-1")
endif()
set(GATEWAY_SDK_ROOT "${_gateway_sdk_default}" CACHE PATH "Bootlin ARM musl SDK directory")
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES GATEWAY_SDK_ROOT)

set(_gateway_cross "${GATEWAY_SDK_ROOT}/bin/arm-buildroot-linux-musleabihf-")
set(CMAKE_C_COMPILER "${_gateway_cross}gcc")
set(CMAKE_CXX_COMPILER "${_gateway_cross}g++")
set(CMAKE_SYSROOT "${GATEWAY_SDK_ROOT}/arm-buildroot-linux-musleabihf/sysroot")

# 配置阶段用静态库做编译探测，实际可执行文件链接由目标构建验证。
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_C_FLAGS_INIT "-mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -pthread")
set(CMAKE_CXX_FLAGS_INIT "${CMAKE_C_FLAGS_INIT}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static")

# 构建工具运行在主机；头文件、库和目标包从 ARM sysroot 查找。
set(CMAKE_FIND_ROOT_PATH "${CMAKE_SYSROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
