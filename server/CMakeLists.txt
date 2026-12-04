cmake_minimum_required(VERSION 3.28)
project(musicbox_server LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# GCC требует явного -fmodules.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  add_compile_options(-fmodules)
endif()

add_compile_options(-Wall -Wextra)

# Boost/Beast — header-only; SQLite3/TagLib — через pkg-config (nix-окружение
# выставляет PKG_CONFIG_PATH и BOOST_ROOT).
find_package(PkgConfig REQUIRED)
pkg_check_modules(SQLITE3 REQUIRED IMPORTED_TARGET sqlite3)
pkg_check_modules(TAGLIB REQUIRED IMPORTED_TARGET taglib)

find_path(BOOST_INCLUDE_DIR boost/beast.hpp HINTS "$ENV{BOOST_ROOT}/include" REQUIRED)
find_path(NLOHMANN_INCLUDE_DIR nlohmann/json.hpp REQUIRED)
find_package(OpenSSL REQUIRED)

add_library(mb_modules OBJECT)
target_sources(mb_modules
  PUBLIC
    FILE_SET CXX_MODULES
    BASE_DIRS src plugins/sdk
    FILES
      src/mb.core.cppm
      src/mb.db.cppm
      src/mb.library.cppm
      src/mb.http.cppm
      src/mb.plugins.cppm
      src/mb.jobs.cppm
      src/mb.net.cppm
      src/mb.enrich.cppm
      src/mb.lyrics.cppm
      src/mb.federation.cppm
      src/mb.delivery.cppm
      plugins/sdk/mb.plugin.cppm
)
target_sources(mb_modules PRIVATE
  src/mb.http_impl.cpp
  src/mb.plugins_impl.cpp
  src/mb.net_impl.cpp
  src/mb.enrich_impl.cpp
  src/mb.lyrics_impl.cpp
  src/mb.federation_impl.cpp
  src/mb.delivery_impl.cpp
)
target_link_libraries(mb_modules PUBLIC ${CMAKE_DL_LIBS} OpenSSL::SSL OpenSSL::Crypto)
target_include_directories(mb_modules PUBLIC
  "${BOOST_INCLUDE_DIR}"
  "${NLOHMANN_INCLUDE_DIR}"
)
target_link_libraries(mb_modules PUBLIC
  PkgConfig::SQLITE3
  PkgConfig::TAGLIB
)

add_executable(musicbox-server src/main.cpp)
target_link_libraries(musicbox-server PRIVATE mb_modules)

enable_testing()
add_executable(mb-enrich-tests tests/test_enrich.cpp)
target_link_libraries(mb-enrich-tests PRIVATE mb_modules)
add_test(NAME mb-enrich-tests COMMAND mb-enrich-tests)
add_executable(mb-lyrics-tests tests/test_lyrics.cpp)
target_link_libraries(mb-lyrics-tests PRIVATE mb_modules)
add_test(NAME mb-lyrics-tests COMMAND mb-lyrics-tests)

add_executable(mb-signature-tests tests/test_signature.cpp)
target_link_libraries(mb-signature-tests PRIVATE mb_modules OpenSSL::Crypto)
add_test(NAME mb-signature-tests COMMAND mb-signature-tests)

add_executable(mb-sign-helper tests/sign_helper.cpp)
target_link_libraries(mb-sign-helper PRIVATE mb_modules OpenSSL::Crypto)
