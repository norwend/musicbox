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
      src/mb.events.cppm
      src/mb.db.cppm
      src/mb.auth.cppm
      src/mb.library.cppm
      src/mb.http.cppm
      src/mb.http.shared.cppm
      src/mb.plugins.cppm
      src/mb.jobs.cppm
      src/mb.net.cppm
      src/mb.federation.cppm
      src/mb.delivery.cppm
      src/mb.watch.cppm
      src/mb.cue.cppm
      src/mb.proc.cppm
      plugins/sdk/mb.plugin.cppm
      src/mb.plugins_impl.cpp
      src/mb.federation_impl.cpp
      src/mb.delivery_impl.cpp
      src/mb.watch_impl.cpp
      src/mb.proc_impl.cpp
)
target_sources(mb_modules PRIVATE
  src/mb.http_impl.cpp
  src/mb.http_shared_impl.cpp
  src/mb.http_core_impl.cpp
  src/mb.http_media_impl.cpp
  src/mb.http_federation_impl.cpp
  src/mb.http_plugins_impl.cpp
  src/mb.net_impl.cpp
  src/mb.cue_impl.cpp
  src/mb.auth_impl.cpp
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

add_executable(mb-signature-tests tests/test_signature.cpp)
target_link_libraries(mb-signature-tests PRIVATE mb_modules OpenSSL::Crypto)
add_test(NAME mb-signature-tests COMMAND mb-signature-tests)

add_executable(mb-sign-helper tests/sign_helper.cpp)
target_link_libraries(mb-sign-helper PRIVATE mb_modules OpenSSL::Crypto)

add_executable(mb-cue-tests tests/test_cue.cpp)
target_link_libraries(mb-cue-tests PRIVATE mb_modules)
add_test(NAME mb-cue-tests COMMAND mb-cue-tests)

add_executable(mb-tags-tests tests/test_tags.cpp)
target_link_libraries(mb-tags-tests PRIVATE mb_modules)
add_test(NAME mb-tags-tests COMMAND mb-tags-tests)

add_executable(mb-cover-tests tests/test_cover.cpp)
target_link_libraries(mb-cover-tests PRIVATE mb_modules)
add_test(NAME mb-cover-tests COMMAND mb-cover-tests)

add_executable(mb-dbreset-tests tests/test_dbreset.cpp)
target_link_libraries(mb-dbreset-tests PRIVATE mb_modules)
add_test(NAME mb-dbreset-tests COMMAND mb-dbreset-tests)

add_executable(mb-search-tests tests/test_search.cpp)
target_link_libraries(mb-search-tests PRIVATE mb_modules)
add_test(NAME mb-search-tests COMMAND mb-search-tests)

add_executable(mb-logging-tests tests/test_logging.cpp)
target_link_libraries(mb-logging-tests PRIVATE mb_modules)
add_test(NAME mb-logging-tests COMMAND mb-logging-tests)

# ASYNC-3: ограниченный пул потоков (submit/overflow).
find_package(Threads REQUIRED)
add_executable(mb-threadpool-tests tests/test_threadpool.cpp)
target_link_libraries(mb-threadpool-tests PRIVATE mb_modules Threads::Threads)
add_test(NAME mb-threadpool-tests COMMAND mb-threadpool-tests)

# ASYNC-6: WAL/busy_timeout при открытии БД (параллельные пишущий/читающий).
add_executable(mb-db-wal-tests tests/test_db_wal.cpp)
target_link_libraries(mb-db-wal-tests PRIVATE mb_modules Threads::Threads)
add_test(NAME mb-db-wal-tests COMMAND mb-db-wal-tests)

# ASYNC-4: лимит тела запроса 512 МБ (upload читается целиком).
add_executable(mb-body-limit-tests tests/test_body_limit.cpp)
target_link_libraries(mb-body-limit-tests PRIVATE mb_modules)
add_test(NAME mb-body-limit-tests COMMAND mb-body-limit-tests)

# AUTH-9: KDF, login/logout/change-password и Bearer-гейт через loopback HTTP.
add_executable(mb-auth-tests tests/test_auth.cpp)
target_link_libraries(mb-auth-tests PRIVATE mb_modules Threads::Threads)
add_test(NAME mb-auth-tests COMMAND mb-auth-tests)

# PLUG-11: юнит-тесты плагинов v4 — тестовый аддон (ABI v4, sidecar) + пример
# lastfm (событийная миграция). Тестовый аддон — не модуль и не пример автора.
add_library(mb-test-plugin-v4 SHARED tests/test_addon_v4.cpp)
target_include_directories(mb-test-plugin-v4 PRIVATE "${NLOHMANN_INCLUDE_DIR}")
set_target_properties(mb-test-plugin-v4 PROPERTIES PREFIX "lib")

# lastfm собирается собственным CMake примера (модули SDK + OpenSSL).
add_subdirectory(plugins/examples/lastfm ${CMAKE_BINARY_DIR}/test-lastfm)

add_executable(mb-plugins-tests tests/test_plugins.cpp)
target_link_libraries(mb-plugins-tests PRIVATE mb_modules Threads::Threads)
add_dependencies(mb-plugins-tests mb-test-plugin-v4 lastfm_addon)
add_test(NAME mb-plugins-tests
         COMMAND mb-plugins-tests $<TARGET_FILE:mb-test-plugin-v4> $<TARGET_FILE:lastfm_addon>)

add_executable(mb-ws-probe tests/ws_probe.cpp)
target_link_libraries(mb-ws-probe PRIVATE mb_modules OpenSSL::Crypto)
