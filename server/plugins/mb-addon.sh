#!/usr/bin/env bash
# mb-addon — скаффолдер и локальный инструментарий для аддонов MusicBox.
#
#   mb-addon new <name> [dir]   создать каркас аддона (модуль mb.<name> + MB_PLUGIN + CMakeLists)
#   mb-addon build [dir]        собрать (CMake + Ninja)
#   mb-addon test [dir]         собрать и прогнать локальные тесты (харнесс из SDK + tests.txt)
#
# Аддон — это модульный юнит + класс; автор пишет класс и одну строку
# MB_PLUGIN(MyAddon); — без extern-деклараций, без типов ABI, без атрибутов.
# Makefile больше не генерируется: единственная сборка — CMake + Ninja (MOD-3).
# Аддоны живут в server/plugins/<name>: CMakeLists шаблона находит SDK в ../sdk.
set -euo pipefail

cmd="${1:-help}"
case "$cmd" in
  new)
    name="${2:?usage: mb-addon new <name> [dir]}"
    dir="${3:-$name}"
    dir="${dir%/}"
    base="$(basename "$dir")"
    class="$(printf '%s' "$name" | sed 's/[^A-Za-z0-9_]/_/g; s/^\([0-9]\)/addon_\1/')"
    mod="$(printf '%s' "$base" | sed 's/[^A-Za-z0-9_]/_/g')"
    mkdir -p "$dir/src"

    cat > "$dir/src/mb.${mod}.cppm" <<EOF
/* mb.${mod}.cppm — аддон «${name}»: класс + одна строка MB_PLUGIN внизу.
 *
 * C-ABI, мост и dlopen скрыты в SDK (mb_kit_entry.h + mb.kit): в авторском коде
 * ни extern-деклараций, ни типов ABI. Header units CMake 4.5 не поддерживает,
 * поэтому include макроса — ровно в GMF (\`module;\`), fallback по §MOD-3 (ADR-0013).
 */
module;

#include <mb_kit_entry.h>

export module mb.${mod};

import mb.kit;

namespace {

class ${class} : public Mb::Addon {
public:
    std::string id() const override { return "org.musicbox.${name}"; }

    std::string manifest() const override {
        return R"({
  "schema": 2,
  "abi": 4,
  "id": "org.musicbox.${name}",
  "name": "${name}",
  "version": "0.1.0",
  "events": [],
  "contributes": {},
  "formSchema": {"type": "object", "properties": {}},
  "permissions": ["network"],
  "runtime": "shared",
  "defaultEnabled": false
})";
    }

    // Примеры переопределений ABI v4 (нужное — раскомментируйте):
    // std::string metadataSearch(const std::string& query_json) override { ... }
    // std::string importSubmit(const std::string& params_json,
    //                          const std::string& staging_dir) override { ... }
    // void configure(const std::string& config_json) override { ... }
    // void init(Mb::Ctx* ctx) override { Mb::Addon::init(ctx); ... }
    // void onEvent(const std::string& type, const std::string& data_json) override { ... }
    // std::string feed(const std::string& query_json) override { ... }
    // std::string trackMenu(const std::string& track_json) override { ... }
    // std::string profileMenu() override { ... }
    // std::string serverMenu() override { ... }
    // std::string action(const std::string& action_id,
    //                    const std::string& payload_json) override { ... }
};

}  // namespace

MB_PLUGIN(${class});
EOF

    cat > "$dir/CMakeLists.txt" <<EOF
cmake_minimum_required(VERSION 3.28)
project(${mod} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# GCC требует явного -fmodules; Clang 17+/19+ — по умолчанию для CXX_MODULES.
set(MB_MODULES_FLAGS "")
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  set(MB_MODULES_FLAGS -fmodules)
endif()

# nlohmann json — только для GMF модуля mb.json (аддон пишет \`import mb.kit;\`).
find_path(NLOHMANN_INCLUDE_DIR nlohmann/json.hpp REQUIRED)

# Аддон — модульный юнит mb.${mod}; точка входа — MB_PLUGIN в GMF-файле.
add_library(${mod} SHARED)
target_sources(${mod}
  PUBLIC
    FILE_SET CXX_MODULES
    BASE_DIRS
      "\${CMAKE_CURRENT_SOURCE_DIR}/../sdk"
      "\${CMAKE_CURRENT_SOURCE_DIR}/src"
    FILES
      "\${CMAKE_CURRENT_SOURCE_DIR}/../sdk/mb.plugin.cppm"
      "\${CMAKE_CURRENT_SOURCE_DIR}/../sdk/mb.json.cppm"
      "\${CMAKE_CURRENT_SOURCE_DIR}/../sdk/mb.kit.cppm"
      "\${CMAKE_CURRENT_SOURCE_DIR}/src/mb.${mod}.cppm"
)
target_include_directories(${mod} PUBLIC
  "\${NLOHMANN_INCLUDE_DIR}"
  "\${CMAKE_CURRENT_SOURCE_DIR}/../sdk"
)
target_compile_options(${mod} PUBLIC \${MB_MODULES_FLAGS})
set_target_properties(${mod} PROPERTIES PREFIX "lib")

# Локальные тесты — общий SDK-харнесс (dlopen/dlsym только в нём и в ядре).
add_executable(mb_harness "\${CMAKE_CURRENT_SOURCE_DIR}/../sdk/host/mb_harness.cpp")
target_sources(mb_harness
  PRIVATE
    FILE_SET CXX_MODULES
    BASE_DIRS "\${CMAKE_CURRENT_SOURCE_DIR}/../sdk"
    FILES "\${CMAKE_CURRENT_SOURCE_DIR}/../sdk/mb.plugin.cppm"
)
target_compile_options(mb_harness PUBLIC \${MB_MODULES_FLAGS})
target_link_libraries(mb_harness PRIVATE \${CMAKE_DL_LIBS})
EOF

    cat > "$dir/tests.txt" <<'EOF'
# Формат: <op>	<args JSON>	<ожидаемая подстрока> (пусто = ожидается пустой результат)
# Операции харнесса: metadataSearch, metadataFetch, importSubmit, configure, event, feed, trackMenu, profileMenu, serverMenu, action.
metadataSearch	{"query":"test"}
EOF

    cat > "$dir/README.md" <<EOF
# Аддон «${name}»

Сгенерировано \`mb-addon new\`. Реализация — \`src/mb.${mod}.cppm\` (класс на
\`mb.kit\` + одна строка \`MB_PLUGIN(${class});\`); ABI-граница и точка входа
скрыты в SDK.

    server/plugins/mb-addon.sh build ${dir}
    server/plugins/mb-addon.sh test ${dir}

Сборка — только CMake + Ninja (Makefile не генерируется). Полный набор
возможностей SDK: docs/addons.md (ABI — §4, DX — §4.1, манифест — §3).
EOF

    echo "создано: $dir/"
    echo "дальше: server/plugins/mb-addon.sh build $dir && server/plugins/mb-addon.sh test $dir"
    ;;

  build)
    dir="${2:-.}"
    dir="${dir%/}"
    cmake -S "$dir" -B "$dir/build" -G Ninja
    cmake --build "$dir/build"
    ;;

  test)
    dir="${2:-.}"
    dir="${dir%/}"
    base="$(basename "$dir")"
    mod="$(printf '%s' "$base" | sed 's/[^A-Za-z0-9_]/_/g')"
    cmake -S "$dir" -B "$dir/build" -G Ninja
    cmake --build "$dir/build"
    "$dir/build/mb_harness" "$dir/build/lib${mod}.so" "$dir/tests.txt"
    ;;

  *)
    echo "usage: mb-addon {new|build|test} <name|dir>" >&2
    exit 1
    ;;
esac
