find_package(Threads REQUIRED)

add_library(gateway_reactor STATIC
    src/event_loop.cpp
    src/timer_queue.cpp
    src/signal_watcher.cpp
    src/tcp_connection.cpp
)
target_include_directories(gateway_reactor PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(gateway_reactor PUBLIC cxx_std_17)
target_link_libraries(gateway_reactor PUBLIC Threads::Threads)
target_compile_options(gateway_reactor PRIVATE -Wall -Wextra -Wpedantic)
