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

add_library(finch_core
  src/hello.cc
  src/document/txt_reader.cc
  src/document/corpus.cc
  src/document/html_document.cc
  src/document/html_dom.cc
  src/document/html_reader.cc
  src/document/simhash.cc
  src/document/duplicate_decision.cc
  src/io/file_read.cc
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
)
target_include_directories(finch_core PUBLIC include)
target_link_libraries(finch_core PUBLIC finch_lexbor finch_utf8cpp finch_cppjieba)
target_compile_options(finch_core PRIVATE -Wall -Wextra -Wpedantic)

enable_testing()
add_executable(test_hello tests/test_hello.cc)
target_link_libraries(test_hello PRIVATE finch_core)
add_test(NAME hello COMMAND test_hello)

# 添加一个测试:模块名 + 测试名,对应 tests/<模块>/test_<名>.cc
function(finch_add_test module name)
  set(target test_${module}_${name})
  add_executable(${target} tests/${module}/test_${name}.cc)
  target_link_libraries(${target} PRIVATE finch_core)
  target_include_directories(${target} PRIVATE tests)  # 让测试能 #include "support/check.hpp"
  add_test(NAME ${module}.${name} COMMAND ${target})
  set_tests_properties(${module}.${name} PROPERTIES
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endfunction()

finch_add_test(base document_id)
finch_add_test(document document)
finch_add_test(document txt_reader)
finch_add_test(io file_read)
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
