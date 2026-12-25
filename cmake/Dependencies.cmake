include(FetchContent)

FetchContent_Declare(lexbor
  URL https://codeload.github.com/lexbor/lexbor/tar.gz/refs/tags/v3.0.0
  URL_HASH SHA256=eafaa79ef9871f0bbb1978eda8677d184f7ecdcaa203d7cd25b3f86e32c014c2
  SOURCE_SUBDIR source
)

FetchContent_MakeAvailable(lexbor)

set(finch_lexbor_sources)

foreach(module core dom html ns tag)
  file(GLOB_RECURSE module_sources CONFIGURE_DEPENDS
    "${lexbor_SOURCE_DIR}/source/lexbor/${module}/*.c"
  )
  list(APPEND finch_lexbor_sources ${module_sources})
endforeach()

file(GLOB_RECURSE finch_lexbor_ports CONFIGURE_DEPENDS
  "${lexbor_SOURCE_DIR}/source/lexbor/ports/posix/*.c"
)

add_library(finch_lexbor STATIC
  ${finch_lexbor_sources}
  ${finch_lexbor_ports}
)

target_include_directories(finch_lexbor SYSTEM PUBLIC
  "${lexbor_SOURCE_DIR}/source"
)

target_compile_definitions(finch_lexbor
  PUBLIC LEXBOR_STATIC
  PRIVATE _POSIX_C_SOURCE=199309L
)

target_link_libraries(finch_lexbor PRIVATE m)

# 引入utfcpp
FetchContent_Declare(utf8cpp
  URL https://codeload.github.com/nemtrif/utfcpp/tar.gz/refs/tags/v4.0.6
  URL_HASH SHA256=6920a6a5d6a04b9a89b2a89af7132f8acefd46e0c2a7b190350539e9213816c0
  SOURCE_SUBDIR source
)

FetchContent_MakeAvailable(utf8cpp)

add_library(finch_utf8cpp INTERFACE)
target_include_directories(finch_utf8cpp SYSTEM INTERFACE
  "${utf8cpp_SOURCE_DIR}/source"
)

# 固定cppjieba及其limonp子模块；不运行上游安装/测试
FetchContent_Declare(cppjieba
  URL https://codeload.github.com/yanyiwu/cppjieba/tar.gz/refs/tags/v5.6.7
  URL_HASH SHA256=08322f7c2a06a88e52eb0fdbc286ec86a85abae5b2a33b1e1430dba50b71960e
  SOURCE_SUBDIR source
)
FetchContent_Declare(limonp
  URL https://codeload.github.com/yanyiwu/limonp/tar.gz/9d74077dfcdf8073536c97a00bb79d7a3c3fdaba
  URL_HASH SHA256=2fff67ade507900ab7acb3c630b7b91232ff882f1b6240990875056befaa731b
  SOURCE_SUBDIR source
)
FetchContent_MakeAvailable(cppjieba limonp)

include(third_party/patches/cppjieba_memory.cmake)
finch_prepare_cppjieba("${cppjieba_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/cppjieba-memory/include")

add_library(finch_cppjieba INTERFACE)
target_include_directories(finch_cppjieba SYSTEM INTERFACE
  "${CMAKE_CURRENT_BINARY_DIR}/cppjieba-memory/include"
  "${limonp_SOURCE_DIR}/include"
)

# 固定 nlohmann_json 与 spdlog，只取头文件；不运行上游 CMake 工程。
FetchContent_Declare(nlohmann_json
  URL https://codeload.github.com/nlohmann/json/tar.gz/refs/tags/v3.11.3
  URL_HASH SHA256=0d8ef5af7f9794e3263480193c491549b2ba6cc74bb018906202ada498a79406
  SOURCE_SUBDIR finch-header-only
)
FetchContent_Declare(spdlog
  URL https://codeload.github.com/gabime/spdlog/tar.gz/refs/tags/v1.15.3
  URL_HASH SHA256=15a04e69c222eb6c01094b5c7ff8a249b36bb22788d72519646fb85feb267e67
  SOURCE_SUBDIR finch-header-only
)
FetchContent_MakeAvailable(nlohmann_json spdlog)

add_library(finch_json INTERFACE)
target_include_directories(finch_json SYSTEM INTERFACE
  "${nlohmann_json_SOURCE_DIR}/include"
)

add_library(finch_spdlog INTERFACE)
target_include_directories(finch_spdlog SYSTEM INTERFACE
  "${spdlog_SOURCE_DIR}/include"
)
