cmake_minimum_required(VERSION 3.14)

find_package(nlohmann_json 3 REQUIRED)

add_executable(impus_unit_tests
  unit_tests.cpp
  ${CMAKE_SOURCE_DIR}/comet/websocket_utils.cpp
)

target_include_directories(impus_unit_tests
  PRIVATE
    ${CMAKE_SOURCE_DIR}/common
    ${CMAKE_SOURCE_DIR}/comet
)

target_link_libraries(impus_unit_tests
  PRIVATE
    impus_common
    nlohmann_json::nlohmann_json
)

add_test(NAME impus_unit_tests COMMAND impus_unit_tests)
