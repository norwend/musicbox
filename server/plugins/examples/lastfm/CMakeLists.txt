cmake_minimum_required(VERSION 3.28)
project(lastfm_addon LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# GCC требует явного -fmodules; Clang 17+/19+ — по умолчанию для CXX_MODULES.
set(MB_MODULES_FLAGS "")
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  set(MB_MODULES_FLAGS -fmodules)
endif()

# nlohmann json — только для GMF модуля mb.json (аддон пишет `import mb.kit;`).
find_path(NLOHMANN_INCLUDE_DIR nlohmann/json.hpp REQUIRED)

# OpenSSL нужен только md5-подписи last.fm: реализация — sdk/host/mb.kit_host.cpp.
find_package(OpenSSL REQUIRED)

# Пример — модульный юнит mb.lastfm. Header units CMake 4.5 не поддерживает,
# поэтому точка входа — `#include <mb_kit_entry.h>` ровно в GMF модуля (ADR-0013).
add_library(lastfm_addon SHARED)
target_sources(lastfm_addon
  PUBLIC
    FILE_SET CXX_MODULES
    BASE_DIRS
      "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk"
      "${CMAKE_CURRENT_SOURCE_DIR}/src"
    FILES
      "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/mb.plugin.cppm"
      "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/mb.json.cppm"
      "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/mb.kit.cppm"
      "${CMAKE_CURRENT_SOURCE_DIR}/src/mb.lastfm.cppm"
)
target_sources(lastfm_addon
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/host/mb.kit_host.cpp"
)
target_include_directories(lastfm_addon PUBLIC
  "${NLOHMANN_INCLUDE_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk"
)
target_link_libraries(lastfm_addon PUBLIC OpenSSL::Crypto)
target_compile_options(lastfm_addon PUBLIC ${MB_MODULES_FLAGS})
set_target_properties(lastfm_addon PROPERTIES PREFIX "lib")
