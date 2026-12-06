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

# Пример — модуль mb.xmpp: интерфейс (mb.xmpp.cppm) + implementation partition
# (mb.xmpp_impl.cpp). Точка входа — одна строка MB_PLUGIN(XmppBridge) в GMF-файле;
# header unit CMake 4.5 не поддерживает, поэтому fallback по §MOD-3 (ADR-0013).
add_library(xmpp_addon SHARED)
target_sources(xmpp_addon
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
      "${CMAKE_CURRENT_SOURCE_DIR}/src/mb.xmpp_impl.cpp"
)
target_include_directories(xmpp_addon PUBLIC
  "${NLOHMANN_INCLUDE_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk"
)
target_compile_options(xmpp_addon PUBLIC ${MB_MODULES_FLAGS})
set_target_properties(xmpp_addon PROPERTIES PREFIX "lib")

# Общий SDK-харнесс: самотест транспорта гоняет его на собранном .so.
# dlopen/dlsym в репозитории остаются только в mb_harness и mb.plugins_impl.cpp.
add_executable(mb_harness "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/host/mb_harness.cpp")
target_sources(mb_harness
  PRIVATE
    FILE_SET CXX_MODULES
    BASE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk"
    FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/mb.plugin.cppm"
)
target_compile_options(mb_harness PUBLIC ${MB_MODULES_FLAGS})
target_link_libraries(mb_harness PRIVATE ${CMAKE_DL_LIBS})

# Самотест транспорта: mock-XMPP на localhost + mb_harness (без dlopen в тесте).
enable_testing()
add_executable(test_xmpp_transport test/test_xmpp_transport.cpp)
target_link_libraries(test_xmpp_transport PRIVATE Threads::Threads)
add_test(NAME xmpp_transport
         COMMAND test_xmpp_transport $<TARGET_FILE:xmpp_addon> $<TARGET_FILE:mb_harness>)
