#!/usr/bin/env bash
# Прямая сборка без CMake — для проверки, что пример самодостаточен.
# Требуется GCC >= 15 (или Clang >= 19) с поддержкой C++23-модулей.
set -euo pipefail
cd "$(dirname "$0")"

CXX=${CXX:-g++}
FLAGS=(-std=c++23 -fmodules -fPIC -O2 -Wall -Wextra -Iinclude)
mkdir -p build

echo "== module interface mb.plugin"
$CXX "${FLAGS[@]}" -x c++ include/mb.plugin.cppm -c -o build/mb.plugin.o

echo "== addon (C++23 + import mb.plugin)"
$CXX "${FLAGS[@]}" src/mock_addon.cpp -c -o build/mock_addon.o

echo "== link shared addon"
$CXX -shared build/mb.plugin.o build/mock_addon.o -o build/libmock_addon.so

echo "== host demo"
$CXX "${FLAGS[@]}" host/mb_host_demo.cpp build/mb.plugin.o -ldl -o build/mb_host_demo

echo "== run"
./build/mb_host_demo build/libmock_addon.so
