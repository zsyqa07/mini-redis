cmake_minimum_required(VERSION 3.20)

project(mini-redis
        VERSION 0.1.0
        DESCRIPTION "A Redis subset in C++17"
        LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

add_compile_options(-Wall -Wextra -Wpedantic)

option(MR_WERROR "Treat warnings as errors" ON)
if(MR_WERROR)
    add_compile_options(-Werror)
endif()

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Threads REQUIRED)


# 数据结构（存储层的 zset 依赖它，所以必须定义在 mr_store 之前）
add_library(mr_ds STATIC
    src/ds/skiplist.cpp
)
target_include_directories(mr_ds PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

# 网络层：复用自研 Reactor 库（rt-server），仅保留字节流收发所需部分
add_library(mr_net STATIC
    src/net/channel.cpp
    src/net/poller.cpp
    src/net/eventloop.cpp
    src/net/socket_util.cpp
    src/net/acceptor.cpp
    src/net/buffer.cpp
    src/net/tcp_connection.cpp
    src/net/timer_queue.cpp
)
target_include_directories(mr_net PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(mr_net PUBLIC Threads::Threads)

# 协议层：RESP 增量解析器 + 回复编码器
add_library(mr_resp STATIC
    src/resp/parser.cpp
    src/resp/writer.cpp
)
target_include_directories(mr_resp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)


# 存储层
add_library(mr_store STATIC
    src/store/store.cpp
)
target_include_directories(mr_store PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(mr_store PUBLIC mr_ds)   # object.h 里的 ZSetObject 用了 SkipList

# 命令层：查表 + 分发 + 各类型 handler
add_library(mr_cmd STATIC
    src/cmd/table.cpp
    src/cmd/string_cmds.cpp
    src/cmd/expire_cmds.cpp
    src/cmd/hash_cmds.cpp
    src/cmd/list_cmds.cpp
    src/cmd/zset_cmds.cpp
    src/cmd/admin_cmds.cpp
)
target_include_directories(mr_cmd PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(mr_cmd PUBLIC mr_resp mr_store)

# 持久化层
add_library(mr_aof STATIC
    src/persistence/aof.cpp
    src/persistence/aof_rewrite.cpp
)
target_include_directories(mr_aof PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(mr_aof PUBLIC mr_resp mr_store)

# 服务端可执行文件
add_executable(mini_redis src/main/main.cpp)
target_link_libraries(mini_redis PRIVATE mr_net mr_resp mr_store mr_cmd mr_aof)

# 测试
enable_testing()
add_executable(test_resp_parser tests/unit/test_resp_parser.cpp)
target_link_libraries(test_resp_parser PRIVATE mr_resp)
add_test(NAME resp_parser COMMAND test_resp_parser)

add_executable(test_resp_writer tests/unit/test_resp_writer.cpp)
target_link_libraries(test_resp_writer PRIVATE mr_resp)
add_test(NAME resp_writer COMMAND test_resp_writer)


add_executable(test_store tests/unit/test_store.cpp)
target_link_libraries(test_store PRIVATE mr_store)
add_test(NAME store COMMAND test_store)


add_executable(test_cmd tests/unit/test_cmd.cpp)
target_link_libraries(test_cmd PRIVATE mr_cmd)
add_test(NAME cmd COMMAND test_cmd)


add_executable(test_expire tests/unit/test_expire.cpp)
target_link_libraries(test_expire PRIVATE mr_cmd)
add_test(NAME expire COMMAND test_expire)


add_executable(test_hash tests/unit/test_hash.cpp)
target_link_libraries(test_hash PRIVATE mr_cmd)
add_test(NAME hash COMMAND test_hash)

add_executable(test_list tests/unit/test_list.cpp)
target_link_libraries(test_list PRIVATE mr_cmd)
add_test(NAME list COMMAND test_list)


add_executable(test_skiplist tests/unit/test_skiplist.cpp)
target_link_libraries(test_skiplist PRIVATE mr_ds)
add_test(NAME skiplist COMMAND test_skiplist)


add_executable(test_zset tests/unit/test_zset.cpp)
target_link_libraries(test_zset PRIVATE mr_cmd)
add_test(NAME zset COMMAND test_zset)


add_executable(test_aof tests/unit/test_aof.cpp)
target_link_libraries(test_aof PRIVATE mr_aof mr_cmd)
add_test(NAME aof COMMAND test_aof)
