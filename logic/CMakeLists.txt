cmake_minimum_required(VERSION 3.14)

find_package(nlohmann_json 3 REQUIRED)

add_executable(logic_server
  main.cpp
  grpc_service.cpp
  http_server.cpp
  user_dao.cpp
  redis_store.cpp
  danmaku_dao.cpp
  group_dao.cpp
  session_dao.cpp
  message_dao.cpp
  user_session_state_dao.cpp
  conversation_store.cpp
  model.cpp
)

target_link_libraries(logic_server
  PRIVATE
    impus_common
    impus_proto
    muduo_net
    muduo_http
    muduo_base
    nlohmann_json::nlohmann_json
    pthread
)
