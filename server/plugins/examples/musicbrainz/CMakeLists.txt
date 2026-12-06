cmake_minimum_required(VERSION 3.28)
project(musicbrainz_addon LANGUAGES CXX)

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

add_library(mb_plugin_module OBJECT)
target_sources(mb_plugin_module
  PUBLIC
    FILE_SET CXX_MODULES
    BASE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk"
    FILES
      "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/mb.plugin.cppm"
      "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/mb.json.cppm"
      "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/mb.kit.cppm"
)
target_include_directories(mb_plugin_module PUBLIC "${NLOHMANN_INCLUDE_DIR}")
target_compile_options(mb_plugin_module PUBLIC ${MB_MODULES_FLAGS})

add_library(musicbrainz_addon SHARED src/musicbrainz_addon.cpp)
target_link_libraries(musicbrainz_addon PRIVATE mb_plugin_module)
set_target_properties(musicbrainz_addon PROPERTIES PREFIX "lib")
