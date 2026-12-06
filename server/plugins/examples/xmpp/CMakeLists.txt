cmake_minimum_required(VERSION 3.28)
project(xmpp_addon LANGUAGES CXX)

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

add_library(mb_plugin_module OBJECT)
target_sources(mb_plugin_module
  PUBLIC
    FILE_SET CXX_MODULES
    BASE_DIRS
      "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk"
      "${CMAKE_CURRENT_SOURCE_DIR}/src"
    FILES
      "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/mb.plugin.cppm"
      "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/mb.json.cppm"
      "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/mb.kit.cppm"
      "${CMAKE_CURRENT_SOURCE_DIR}/src/mb.xmpp.cppm"
      # implementation partition `module mb.xmpp:impl;` — тоже модульный юнит.
      "${CMAKE_CURRENT_SOURCE_DIR}/src/mb.xmpp_impl.cpp"
)
target_include_directories(mb_plugin_module PUBLIC "${NLOHMANN_INCLUDE_DIR}")
target_compile_options(mb_plugin_module PUBLIC ${MB_MODULES_FLAGS})

add_library(xmpp_addon SHARED src/xmpp_addon.cpp)
target_link_libraries(xmpp_addon PRIVATE mb_plugin_module)
set_target_properties(xmpp_addon PROPERTIES PREFIX "lib")

# Самотест транспорта: mock-XMPP на localhost + собранный .so (dlopen).
# Переделка теста на общий SDK-харнесс — MOD-3.
add_executable(test_xmpp_transport test/test_xmpp_transport.cpp)
target_link_libraries(test_xmpp_transport PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
