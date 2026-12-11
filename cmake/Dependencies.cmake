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
