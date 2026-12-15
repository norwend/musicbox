cmake_minimum_required(VERSION 3.28)
project(mbcore LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_compile_options(-Wall -Wextra)

find_path(NLOHMANN_INCLUDE_DIR nlohmann/json.hpp REQUIRED
  HINTS "${NLOHMANN_INCLUDE_DIR}"
        "$ENV{HOMEBREW_PREFIX}/opt/nlohmann-json/include"
        "/opt/homebrew/opt/nlohmann-json/include")

add_library(mbcore STATIC
  src/api.cpp
  src/capi.cpp
  src/http.cpp
  src/http_posix.cpp
  src/library.cpp
  src/offline.cpp
  src/queue.cpp
)
target_include_directories(mbcore PUBLIC include "${NLOHMANN_INCLUDE_DIR}")

enable_testing()
add_executable(mbcore-tests tests/test_main.cpp tests/fake_http.hpp)
target_link_libraries(mbcore-tests PRIVATE mbcore)
add_test(NAME mbcore-tests COMMAND mbcore-tests)

find_package(Threads REQUIRED)
add_executable(mbcore-mvp-tests tests/test_mvp.cpp tests/fake_http.hpp)
target_link_libraries(mbcore-mvp-tests PRIVATE mbcore Threads::Threads)
add_test(NAME mbcore-mvp-tests COMMAND mbcore-mvp-tests)

add_executable(mbcore-offline-tests tests/test_offline.cpp tests/fake_http.hpp)
target_link_libraries(mbcore-offline-tests PRIVATE mbcore)
add_test(NAME mbcore-offline-tests COMMAND mbcore-offline-tests)

add_executable(mbcore-http-timeout-tests tests/test_http_timeout.cpp)
target_link_libraries(mbcore-http-timeout-tests PRIVATE mbcore Threads::Threads)
add_test(NAME mbcore-http-timeout-tests COMMAND mbcore-http-timeout-tests)

# AUTH-9: login/logout/change-password в ApiClient и C-API.
add_executable(mbcore-auth-tests tests/test_auth.cpp tests/fake_http.hpp)
target_link_libraries(mbcore-auth-tests PRIVATE mbcore Threads::Threads)
add_test(NAME mbcore-auth-tests COMMAND mbcore-auth-tests)

# ASYNC-1: конкурентность одного клиента (HTTP/очередь/кэш избранного/C-API).
add_executable(mbcore-concurrency-tests tests/test_concurrency.cpp)
target_link_libraries(mbcore-concurrency-tests PRIVATE mbcore Threads::Threads)
add_test(NAME mbcore-concurrency-tests COMMAND mbcore-concurrency-tests)

add_executable(mbcore-integration tests/integration.cpp)
target_link_libraries(mbcore-integration PRIVATE mbcore)
