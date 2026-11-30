cmake_minimum_required(VERSION 3.18)
project(industrial_gateway VERSION 2.0.0 LANGUAGES CXX)

# 编辑器复用实际编译参数，避免 IntelliSense 缺少头文件搜索路径。
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "Build this Linux project inside WSL or Linux.")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)


option(GATEWAY_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
if(GATEWAY_ENABLE_SANITIZERS)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

include(cmake/business-deps.cmake)


add_library(gateway_contracts INTERFACE)
target_include_directories(gateway_contracts INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(gateway_contracts INTERFACE cxx_std_17)

add_library(gateway_collector STATIC src/modbus_collector.cpp)
target_link_libraries(gateway_collector PUBLIC gateway_contracts PRIVATE GatewayDeps::modbus)
target_compile_options(gateway_collector PRIVATE -Wall -Wextra -Wpedantic)

add_subdirectory(vendor/reactor)
add_library(gateway_scheduler STATIC src/collection_scheduler.cpp)
target_link_libraries(gateway_scheduler PUBLIC gateway_collector gateway_reactor)
target_compile_options(gateway_scheduler PRIVATE -Wall -Wextra -Wpedantic)

add_library(gateway_store STATIC src/sqlite_store.cpp)
target_link_libraries(gateway_store PUBLIC gateway_contracts PRIVATE GatewayDeps::sqlite3)
target_compile_options(gateway_store PRIVATE -Wall -Wextra -Wpedantic)
add_library(gateway_storage_writer STATIC src/storage_writer.cpp)
target_link_libraries(gateway_storage_writer PUBLIC gateway_store gateway_reactor)
target_compile_options(gateway_storage_writer PRIVATE -Wall -Wextra -Wpedantic)

add_library(gateway_mqtt_wire STATIC src/mqtt_wire.cpp)
target_link_libraries(gateway_mqtt_wire PUBLIC gateway_contracts PRIVATE GatewayDeps::json)
target_compile_options(gateway_mqtt_wire PRIVATE -Wall -Wextra -Wpedantic)
add_library(gateway_mqtt STATIC src/mqtt_client.cpp)
target_link_libraries(gateway_mqtt PUBLIC gateway_contracts gateway_reactor PRIVATE GatewayDeps::mosquitto)
target_compile_options(gateway_mqtt PRIVATE -Wall -Wextra -Wpedantic)
add_library(gateway_uploader STATIC src/outbox_uploader.cpp)
target_link_libraries(gateway_uploader PUBLIC gateway_storage_writer gateway_mqtt gateway_mqtt_wire)
target_compile_options(gateway_uploader PRIVATE -Wall -Wextra -Wpedantic)
add_library(gateway_receiver_store STATIC src/receiver_store.cpp)
target_link_libraries(gateway_receiver_store PUBLIC gateway_mqtt_wire PRIVATE GatewayDeps::sqlite3)
target_compile_options(gateway_receiver_store PRIVATE -Wall -Wextra -Wpedantic)

add_library(gateway_status STATIC src/gateway_status.cpp src/status_server.cpp)
target_link_libraries(gateway_status PUBLIC gateway_scheduler gateway_uploader PRIVATE GatewayDeps::json)
target_compile_options(gateway_status PRIVATE -Wall -Wextra -Wpedantic)

add_executable(gateway_outbox apps/outbox_main.cpp)
target_link_libraries(gateway_outbox PRIVATE gateway_store)
target_compile_options(gateway_outbox PRIVATE -Wall -Wextra -Wpedantic)

add_executable(gateway_upload apps/upload_main.cpp)
target_link_libraries(gateway_upload PRIVATE gateway_uploader)
target_compile_options(gateway_upload PRIVATE -Wall -Wextra -Wpedantic)
add_executable(gateway_receiver apps/receiver_main.cpp)
target_link_libraries(gateway_receiver PRIVATE gateway_receiver_store gateway_mqtt)
target_compile_options(gateway_receiver PRIVATE -Wall -Wextra -Wpedantic)

add_library(gateway_config STATIC src/app_config.cpp)
target_link_libraries(gateway_config PUBLIC gateway_scheduler PRIVATE GatewayDeps::json)
target_compile_options(gateway_config PRIVATE -Wall -Wextra -Wpedantic)
add_library(gateway_application STATIC src/gateway_application.cpp src/log.cpp src/sample_key.cpp)
target_link_libraries(gateway_application PUBLIC gateway_config gateway_status GatewayDeps::json)
target_compile_options(gateway_application PRIVATE -Wall -Wextra -Wpedantic)
add_executable(gateway_service apps/service_main.cpp)
target_link_libraries(gateway_service PRIVATE gateway_application)
target_compile_options(gateway_service PRIVATE -Wall -Wextra -Wpedantic)

add_executable(gateway_rtu_read_once apps/rtu_read_once.cpp)
target_link_libraries(gateway_rtu_read_once PRIVATE gateway_config gateway_collector)
target_compile_options(gateway_rtu_read_once PRIVATE -Wall -Wextra -Wpedantic)

include(CTest)
if(BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    find_program(MOSQUITTO_BROKER mosquitto REQUIRED)
    find_program(SQLITE3_EXECUTABLE sqlite3 REQUIRED)
    add_test(NAME gateway_v2_pty
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_v2.py"
                "$<TARGET_FILE:gateway_service>" "$<TARGET_FILE:gateway_rtu_read_once>"
                "${MOSQUITTO_BROKER}" "$<TARGET_FILE:gateway_receiver>" "$<TARGET_FILE:gateway_upload>")
    set_tests_properties(gateway_v2_pty PROPERTIES TIMEOUT 30)
endif()
