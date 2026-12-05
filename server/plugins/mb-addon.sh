#!/usr/bin/env bash
# mb-addon — скаффолдер и локальный инструментарий для аддонов MusicBox.
#
#   mb-addon new <name> [dir]   создать шаблон аддона (класс на mb.kit + Makefile + tests.txt)
#   mb-addon build [dir]        собрать (make)
#   mb-addon test [dir]         прогнать локальные тесты (харнесс из SDK + tests.txt)
#
# Аддоны живут в server/plugins/<name> (Makefile шаблона находит SDK в ../sdk).
set -euo pipefail

cmd="${1:-help}"
case "$cmd" in
  new)
    name="${2:?usage: mb-addon new <name> [dir]}"
    dir="${3:-$name}"
    class="$(printf '%s' "$name" | sed 's/[^A-Za-z0-9_]/_/g; s/^\([0-9]\)/addon_\1/')"
    mkdir -p "$dir/src"

    cat > "$dir/src/addon.cpp" <<EOF
import mb.kit;

namespace {

class ${class} : public mb::addon {
public:
    std::string id() const override { return "org.musicbox.${name}"; }

    std::string manifest() const override {
        return R"({
  "schema": 1,
  "abi": 3,
  "id": "org.musicbox.${name}",
  "name": "${name}",
  "version": "0.1.0",
  "capabilities": [],
  "configSchema": {"type": "object", "properties": {}},
  "permissions": ["network"],
  "runtime": "shared",
  "defaultEnabled": false
})";
    }

    // Примеры переопределений (нужное — раскомментируйте):
    // std::string metadata_search(const std::string& query) override { ... }
    // std::string import_submit(const std::string& params) override { ... }
    // void configure(const std::string& config_json) override { ... }
    // void init(mb_ctx_v1* ctx) override { mb::addon::init(ctx); ... }
};

}  // namespace

extern "C" __attribute__((visibility("default")))
const mb_plugin_v1* mb_plugin_entry() {
    return mb::bridge<${class}>::vtable();
}
EOF

    cat > "$dir/Makefile" <<'EOF'
CXX ?= g++
CXXFLAGS ?= -std=c++23 -fmodules -O2 -Wall -Wextra
BUILD := build
SDK_DIR ?= ../sdk
NAME := __NAME__

STDCXX_DIR := $(shell LC_ALL=C echo | $(CXX) -x c++ -E -v - 2>&1 | sed -n 's|^ \(.*include/c++/[0-9.]*\)/$$|\1|p' | head -1)
STD_CC := $(STDCXX_DIR)/bits/std.cc

.DEFAULT_GOAL := all
all: $(BUILD)/lib$(NAME).so

$(BUILD)/std.o: | $(BUILD)
	$(CXX) $(CXXFLAGS) -fPIC -w -fsearch-include-path -c $(STD_CC) -o $@

$(BUILD)/mb.plugin.o: $(SDK_DIR)/mb.plugin.cppm | $(BUILD)
	$(CXX) $(CXXFLAGS) -fPIC -x c++ $< -c -o $@

$(BUILD)/mb.kit.o: $(SDK_DIR)/mb.kit.cppm $(BUILD)/mb.plugin.o $(BUILD)/std.o
	$(CXX) $(CXXFLAGS) -fPIC -x c++ $< -c -o $@

$(BUILD)/addon.o: src/addon.cpp $(BUILD)/mb.kit.o
	$(CXX) $(CXXFLAGS) -fPIC -c $< -o $@

$(BUILD)/lib$(NAME).so: $(BUILD)/addon.o $(BUILD)/mb.kit.o $(BUILD)/mb.plugin.o $(BUILD)/std.o
	$(CXX) -shared $^ -o $@

$(BUILD)/mb_harness: $(SDK_DIR)/host/mb_harness.cpp $(BUILD)/mb.plugin.o $(BUILD)/std.o
	$(CXX) $(CXXFLAGS) $< $(BUILD)/mb.plugin.o $(BUILD)/std.o -ldl -o $@

test: $(BUILD)/lib$(NAME).so $(BUILD)/mb_harness
	./$(BUILD)/mb_harness $(BUILD)/lib$(NAME).so tests.txt

$(BUILD):
	mkdir -p $@

clean:
	rm -rf $(BUILD) gcm.cache

.PHONY: all test clean
EOF
    sed -i "s/__NAME__/${name}/" "$dir/Makefile"

    cat > "$dir/tests.txt" <<'EOF'
# Формат: <op>	<args JSON>	<ожидаемая подстрока> (пусто = пустой результат)
metadata_search	{"query":"test"}	
EOF

    cat > "$dir/README.md" <<EOF
# Аддон «${name}»

Сгенерировано \`mb-addon new\`. Реализация — \`src/addon.cpp\` (класс на \`mb.kit\`).

    mb-addon build ${dir}
    mb-addon test ${dir}

Полный набор возможностей SDK: docs/addons.md (ABI — §4, DX — §4.1, манифест — §3).
EOF

    echo "создано: $dir/"
    echo "дальше: mb-addon build $dir && mb-addon test $dir"
    ;;

  build)
    make -C "${2:-.}"
    ;;

  test)
    make -C "${2:-.}" test
    ;;

  *)
    echo "usage: mb-addon {new|build|test} <name|dir>" >&2
    exit 1
    ;;
esac
