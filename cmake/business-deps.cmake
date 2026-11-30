# 两种构建共用业务 target；这里只负责选择依赖来自哪里。
if(NOT CMAKE_CROSSCOMPILING)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LIBMODBUS REQUIRED IMPORTED_TARGET libmodbus)
    pkg_check_modules(SQLITE3 REQUIRED IMPORTED_TARGET sqlite3)
    pkg_check_modules(MOSQUITTO REQUIRED IMPORTED_TARGET libmosquitto)
    find_package(nlohmann_json REQUIRED)
    add_library(GatewayDeps::modbus ALIAS PkgConfig::LIBMODBUS)
    add_library(GatewayDeps::sqlite3 ALIAS PkgConfig::SQLITE3)
    add_library(GatewayDeps::mosquitto ALIAS PkgConfig::MOSQUITTO)
    add_library(GatewayDeps::json ALIAS nlohmann_json::nlohmann_json)
else()
    # 显式导入 ARM .a：不让主机 pkg-config 的 /usr/lib 混入交叉构建。
    set(GATEWAY_ARM_DEPS "${CMAKE_SOURCE_DIR}/build/arm-deps/install"
        CACHE PATH "ARM musl business dependency prefix")
    find_package(Threads REQUIRED)
    foreach(dep IN ITEMS modbus sqlite3 mosquitto)
        set(archive "${GATEWAY_ARM_DEPS}/lib/lib${dep}.a")
        if(NOT EXISTS "${archive}")
            message(FATAL_ERROR "Missing ${archive}; run bash scripts/build-arm-deps.sh first.")
        endif()
        add_library(GatewayDeps::${dep} STATIC IMPORTED)
        set_target_properties(GatewayDeps::${dep} PROPERTIES
            IMPORTED_LOCATION "${archive}"
            INTERFACE_INCLUDE_DIRECTORIES "${GATEWAY_ARM_DEPS}/include")
    endforeach()
    # 静态库的依赖也必须传递到最终 executable。
    set_property(TARGET GatewayDeps::sqlite3 PROPERTY
        INTERFACE_LINK_LIBRARIES "Threads::Threads;m")
    set_property(TARGET GatewayDeps::mosquitto PROPERTY
        INTERFACE_LINK_LIBRARIES "Threads::Threads;rt")
    if(NOT EXISTS "${GATEWAY_ARM_DEPS}/include/nlohmann/json.hpp")
        message(FATAL_ERROR "Missing ARM JSON header; run bash scripts/build-arm-deps.sh first.")
    endif()
    add_library(GatewayDeps::json INTERFACE IMPORTED)
    set_target_properties(GatewayDeps::json PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${GATEWAY_ARM_DEPS}/include")
endif()
