cmake_minimum_required(VERSION 3.14)

find_package(Threads REQUIRED)

add_library(ws_client_lib STATIC ws_client_lib.cpp)
target_link_libraries(ws_client_lib PRIVATE Threads::Threads)

add_executable(ws_client_cli ws_client_cli.cpp)
target_link_libraries(ws_client_cli PRIVATE Threads::Threads ws_client_lib)

add_executable(load_tester load_tester.cpp)
target_link_libraries(load_tester PRIVATE Threads::Threads ws_client_lib)

add_executable(async_ws_bench async_ws_bench.cpp)
target_link_libraries(async_ws_bench PRIVATE Threads::Threads)

add_executable(http_bench http_bench.cpp)
target_link_libraries(http_bench PRIVATE Threads::Threads)
