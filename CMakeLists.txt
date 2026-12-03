cmake_minimum_required(VERSION 3.14)
project(impus LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# 默认使用 Release 构建以获得生产级吞吐表现
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# 让 #include <muduo/...> 优先命中本仓库内嵌的定制版 muduo（支持 HTTP body() 且零 Boost 依赖）
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/third_party)
add_subdirectory(third_party/muduo/base)
add_subdirectory(third_party/muduo/net)

option(BUILD_WEB_DEMO "Build lightweight static web demo server" ON)
option(BUILD_LOAD_TEST "Build epoll/WebSocket/HTTP benchmark tools" ON)
option(BUILD_TESTS "Build C++ unit test suite" ON)

add_subdirectory(proto)
add_subdirectory(common)
add_subdirectory(logic)
add_subdirectory(comet)
add_subdirectory(job)

if(BUILD_WEB_DEMO)
  add_subdirectory(web_demo)
endif()

if(BUILD_LOAD_TEST)
  add_subdirectory(load_test)
endif()

if(BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
