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

add_library(mb_plugin_module OBJECT)
target_sources(mb_plugin_module
  PUBLIC
    FILE_SET CXX_MODULES FILES
      "${CMAKE_CURRENT_SOURCE_DIR}/include/mb.plugin.cppm"
)
target_include_directories(mb_plugin_module PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_options(mb_plugin_module PUBLIC ${MB_MODULES_FLAGS})

add_library(mock_addon SHARED src/mock_addon.cpp)
target_link_libraries(mock_addon PRIVATE mb_plugin_module)
target_include_directories(mock_addon PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
set_target_properties(mock_addon PROPERTIES PREFIX "lib")

add_executable(mb_host_demo host/mb_host_demo.cpp)
target_link_libraries(mb_host_demo PRIVATE mb_plugin_module ${CMAKE_DL_LIBS})
target_include_directories(mb_host_demo PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
