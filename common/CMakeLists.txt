cmake_minimum_required(VERSION 3.14)

find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED)

add_library(impus_common
  config.cpp
  logging.cpp
  password_hash.cpp
  mysql_pool.cpp
  redis_pool.cpp
  kafka_producer.cpp
  kafka_consumer.cpp
  thread_pool.cpp
)

target_include_directories(impus_common
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(impus_common
  PUBLIC
    Threads::Threads
    OpenSSL::Crypto
    mysqlclient
    hiredis
    muduo_base
    rdkafka++
    rdkafka
)
