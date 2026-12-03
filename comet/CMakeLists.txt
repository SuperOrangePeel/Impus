cmake_minimum_required(VERSION 3.14)

find_package(nlohmann_json 3 REQUIRED)

add_executable(comet_server
  main.cpp
  app.cpp
  comet_server.cpp
  comet_grpc_service.cpp
  websocket_utils.cpp
)

target_link_libraries(comet_server
  PRIVATE
    impus_common
    impus_proto
    muduo_net
    muduo_base
    grpc++
    grpc
    pthread
    nlohmann_json::nlohmann_json
)
