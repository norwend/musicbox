cmake_minimum_required(VERSION 3.28)
project(mock_addon LANGUAGES CXX)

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

# Эталонный пример — модульный юнит mb.mock. Header units CMake 4.5 не
# поддерживает, поэтому точка входа — `#include <mb_kit_entry.h>` ровно в GMF
# модуля (fallback по §MOD-3, зафиксирован в ADR-0013).
add_library(mock_addon SHARED)
target_sources(mock_addon
  PUBLIC
    FILE_SET CXX_MODULES
    BASE_DIRS
      "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk"
      "${CMAKE_CURRENT_SOURCE_DIR}/src"
    FILES
      "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/mb.plugin.cppm"
      "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/mb.json.cppm"
      "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/mb.kit.cppm"
      "${CMAKE_CURRENT_SOURCE_DIR}/src/mb.mock.cppm"
)
target_include_directories(mock_addon PUBLIC
  "${NLOHMANN_INCLUDE_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk"
)
target_compile_options(mock_addon PUBLIC ${MB_MODULES_FLAGS})
set_target_properties(mock_addon PROPERTIES PREFIX "lib")

# Локальные тесты — общий SDK-харнесс (dlopen/dlsym в репозитории остаются
# только здесь и в server/src/mb.plugins_impl.cpp).
add_executable(mb_harness "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/host/mb_harness.cpp")
target_sources(mb_harness
  PRIVATE
    FILE_SET CXX_MODULES
    BASE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk"
    FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/mb.plugin.cppm"
)
target_compile_options(mb_harness PUBLIC ${MB_MODULES_FLAGS})
target_link_libraries(mb_harness PRIVATE ${CMAKE_DL_LIBS})
