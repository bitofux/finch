cmake_minimum_required(VERSION 3.20)
project(finch LANGUAGES C CXX)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSION OFF)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(cmake/Dependencies.cmake)
find_package(Threads REQUIRED)

add_library(finch_core
  src/hello.cc
  src/document/txt_reader.cc
  src/document/corpus.cc
  src/document/html_document.cc
  src/document/html_dom.cc
  src/document/html_reader.cc
  src/document/simhash.cc
  src/document/duplicate_decision.cc
  src/document/record_format.cc
  src/document/document_store.cc
  src/document/document_url.cc
  src/io/file_read.cc
  src/io/path_open.cc
  src/text/normalize.cc
  src/text/english_tokenizer.cc
  src/text/stop_words.cc
  src/text/term_frequency.cc
  src/text/text_pipeline.cc
  src/text/cppjieba_tokenizer.cc
  src/index/lexicon.cc
  src/index/posting.cc
  src/index/inverted_index.cc
  src/index/weighted_index.cc
  src/query/recommendation.cc
  src/query/query.cc
  src/query/candidates.cc
  src/query/ranking.cc
  src/query/top_k.cc
  src/query/summary.cc
  src/query/highlight.cc
  src/snapshot/manifest.cc
  src/snapshot/writer.cc
  src/snapshot/reader.cc
  src/observability/logger.cc
  src/observability/server_metrics.cc
  src/observability/log_settings.cc
  src/config/flat_json.cc
)
target_include_directories(finch_core PUBLIC include)
target_link_libraries(finch_core PUBLIC finch_lexbor finch_utf8cpp finch_cppjieba PRIVATE finch_json finch_spdlog)
target_compile_options(finch_core PRIVATE -Wall -Wextra -Wpedantic)

# finch_runtime
add_library(finch_runtime
  src/protocol/frame_decoder.cc
  src/protocol/frame_codec.cc
  src/protocol/client.cc
  src/cache/versioned_lru.cc
  src/snapshot/manager.cc
  src/snapshot/loader.cc
  src/concurrency/worker_pool.cc
  src/service/search_task.cc
  src/service/completion.cc
  src/io/socket_ops.cc
  src/io/buffer.cc
  src/io/listener.cc
  src/io/epoll_ops.cc
  src/io/eventfd_wakeup.cc
  src/io/signalfd_source.cc
  src/io/deadline_queue.cc
  src/io/deadline_timer.cc
  src/protocol/connection.cc
  src/service/business_request.cc
  src/service/search_service.cc
  src/base/connection_identity.cc
  src/service/routed_payload.cc
  src/service/completion_queue.cc
  src/server/completion_wakeup.cc
  src/server/search_job.cc
  src/server/protocol_connection_core.cc
  src/server/online_server.cc
  src/server/server_settings.cc
  src/server/snapshot_reloader.cc
)
target_include_directories(finch_runtime PUBLIC include)
target_link_libraries(finch_runtime PUBLIC finch_core Threads::Threads PRIVATE finch_json)
target_compile_options(finch_runtime PRIVATE -Wall -Wextra -Wpedantic)

# finch_gateway：HTTP 网关，依赖 runtime，Finch 本体不依赖它
add_library(finch_gateway
  src/gateway/http_request.cc
  src/gateway/translate.cc
  src/gateway/gateway_task.cc
  src/gateway/access_log.cc
  src/gateway/options.cc
)
target_include_directories(finch_gateway PUBLIC include)
target_link_libraries(finch_gateway PUBLIC finch_runtime PRIVATE finch_json)
target_compile_options(finch_gateway PRIVATE -Wall -Wextra -Wpedantic)

add_executable(finch-gateway apps/gateway/main.cc)
target_link_libraries(finch-gateway PRIVATE finch_gateway)
target_compile_options(finch-gateway PRIVATE -Wall -Wextra -Wpedantic)

# finch-loadgen：性能基准的闭环发生器
add_executable(finch-loadgen tools/bench/loadgen.cc)
target_link_libraries(finch-loadgen PRIVATE finch_runtime finch_json)
target_compile_options(finch-loadgen PRIVATE -Wall -Wextra -Wpedantic)

enable_testing()
add_executable(test_hello tests/test_hello.cc)
target_link_libraries(test_hello PRIVATE finch_core)
add_test(NAME hello COMMAND test_hello)

# 添加一个测试:模块名 + 测试名,对应 tests/<模块>/test_<名>.cc
function(finch_add_test module name)
  set(target test_${module}_${name})
  add_executable(${target} tests/${module}/test_${name}.cc)
  target_link_libraries(${target} PRIVATE finch_core finch_runtime)
  target_include_directories(${target} PRIVATE tests)  # 让测试能 #include "support/check.hpp"
  add_test(NAME ${module}.${name} COMMAND ${target})
  set_tests_properties(${module}.${name} PROPERTIES
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endfunction()

finch_add_test(base document_id)
finch_add_test(document document)
finch_add_test(document txt_reader)
finch_add_test(io file_read)
finch_add_test(io buffer)
finch_add_test(document corpus)
finch_add_test(document lexbor)
finch_add_test(document html_document)
finch_add_test(document html_dom)
finch_add_test(document html_reader)
finch_add_test(document simhash)
finch_add_test(document duplicate_decision)
finch_add_test(base unicode)
finch_add_test(base result)
finch_add_test(text normalize)
finch_add_test(text english_tokenizer)
finch_add_test(text stop_words)
finch_add_test(text term_frequency)
finch_add_test(text text_pipeline)
finch_add_test(text corpus_analysis)
finch_add_test(text cppjieba_tokenizer)
finch_add_test(text recommendation)
finch_add_test(index lexicon)
finch_add_test(index posting)
finch_add_test(index inverted_index)
finch_add_test(index weighted_index)
finch_add_test(query recommendation)
finch_add_test(query query)
finch_add_test(query candidates)
finch_add_test(query ranking)
finch_add_test(query top_k)
finch_add_test(query summary)
finch_add_test(query highlight)
finch_add_test(document record_format)
finch_add_test(document document_store)
finch_add_test(document document_url)
finch_add_test(document indexer_base_url)
finch_add_test(gateway http_request)
finch_add_test(gateway translate)
finch_add_test(gateway gateway_task)
finch_add_test(gateway access_log)
finch_add_test(gateway gateway_options)
finch_add_test(gateway gateway_process)
add_dependencies(test_gateway_gateway_process finch-indexer finch-server finch-gateway)
set_tests_properties(gateway.gateway_process PROPERTIES TIMEOUT 120)
foreach(name http_request translate gateway_task access_log gateway_options)
  target_link_libraries(test_gateway_${name} PRIVATE finch_gateway)
endforeach()
target_link_libraries(test_gateway_access_log PRIVATE finch_json)
finch_add_test(snapshot manifest)
finch_add_test(snapshot writer)
finch_add_test(snapshot reader)
finch_add_test(snapshot manager)
finch_add_test(snapshot loader)
finch_add_test(io path_open)
finch_add_test(observability logger)
finch_add_test(observability server_metrics)
finch_add_test(config flat_json)
finch_add_test(observability log_settings)
finch_add_test(protocol frame_decoder)
finch_add_test(protocol frame_codec)
finch_add_test(protocol client)
finch_add_test(cache versioned_lru)
finch_add_test(concurrency task_queue)
finch_add_test(concurrency worker_pool)
finch_add_test(service search_task)
finch_add_test(service completion)
finch_add_test(io socket_ops)
finch_add_test(io listener)
finch_add_test(io epoll_ops)
finch_add_test(io eventfd_wakeup)
finch_add_test(io signalfd_source)
finch_add_test(io deadline_queue)
finch_add_test(io deadline_timer)
finch_add_test(protocol connection)
finch_add_test(service business_request)
finch_add_test(service search_service)
finch_add_test(base connection_identity)
finch_add_test(service routed_payload)
finch_add_test(service completion_queue)
finch_add_test(server completion_wakeup)
finch_add_test(server search_job)
finch_add_test(server protocol_connection_core)
finch_add_test(server online_server)
finch_add_test(server server_settings)
finch_add_test(server snapshot_reloader)
finch_add_test(server server_process)
finch_add_test(server hot_reload)
finch_add_test(cli network)

add_executable(finch-indexer apps/indexer/main.cc apps/indexer/options.cc)
target_link_libraries(finch-indexer PRIVATE finch_core)
target_compile_options(finch-indexer PRIVATE -Wall -Wextra -Wpedantic)

add_executable(finch-cli apps/cli/main.cc apps/cli/options.cc apps/cli/network.cc)
target_link_libraries(finch-cli PRIVATE finch_core finch_runtime finch_json)
target_compile_options(finch-cli PRIVATE -Wall -Wextra -Wpedantic)

add_executable(finch-server apps/server/main.cc)
target_link_libraries(finch-server PRIVATE finch_runtime)
target_compile_options(finch-server PRIVATE -Wall -Wextra -Wpedantic)

add_dependencies(test_server_server_process finch-server finch-indexer)
add_dependencies(test_server_hot_reload finch-server finch-indexer)
add_dependencies(test_document_indexer_base_url finch-indexer finch-cli)
add_dependencies(test_cli_network finch-cli)

# 评测脚本的纯函数测试；没有 Python3 时跳过
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  add_test(NAME tools.eval_search
    COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_SOURCE_DIR}/tools/test_eval_search.py)
  add_test(NAME tools.smoke
    COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_SOURCE_DIR}/tools/test_smoke.py)
  # 基准链路冒烟：极短窗口，只验证三条路径无错误，不产生性能结论
  # ASan 构建改用 english 分词和英文查询
  set(finch_bench_smoke_extra "")
  if(CMAKE_CXX_FLAGS MATCHES "fsanitize=[a-z,]*address")
    set(finch_bench_smoke_extra --tokenizer english
      --queries ${CMAKE_SOURCE_DIR}/tools/smoke-queries-en.json)
  endif()
  add_test(NAME tools.benchmark_smoke
    COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_SOURCE_DIR}/tools/benchmark.py
      --build-dir ${CMAKE_BINARY_DIR} --corpus ${CMAKE_SOURCE_DIR}/tests/data
      --seconds 0.2 --repeats 1 --concurrency 2 --max-connections 200 ${finch_bench_smoke_extra}
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
  set_tests_properties(tools.benchmark_smoke PROPERTIES TIMEOUT 120)
endif()
