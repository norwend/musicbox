cmake_minimum_required(VERSION 3.28)
project(telegrambot_addon LANGUAGES CXX)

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
find_package(Threads REQUIRED)

# Пример — модульный юнит mb.telegrambot (GMF: <signal.h> + mb_kit_entry.h).
# Header units CMake 4.5 не поддерживает — fallback по §MOD-3 (ADR-0013).
add_library(telegrambot_addon SHARED)
target_sources(telegrambot_addon
  PUBLIC
    FILE_SET CXX_MODULES
    BASE_DIRS
      "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk"
      "${CMAKE_CURRENT_SOURCE_DIR}/src"
    FILES
      "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/mb.plugin.cppm"
      "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/mb.json.cppm"
      "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/mb.kit.cppm"
      "${CMAKE_CURRENT_SOURCE_DIR}/src/mb.telegrambot.cppm"
)
target_include_directories(telegrambot_addon PUBLIC
  "${NLOHMANN_INCLUDE_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk"
)
target_link_libraries(telegrambot_addon PUBLIC Threads::Threads)
target_compile_options(telegrambot_addon PUBLIC ${MB_MODULES_FLAGS})
set_target_properties(telegrambot_addon PROPERTIES PREFIX "lib")
