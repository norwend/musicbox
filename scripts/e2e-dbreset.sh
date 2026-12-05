#!/usr/bin/env bash
# E2E REMARK-3: смена --library при той же --data полностью сбрасывает
# библиотечные таблицы, settings (профиль) сохраняются, повторный запуск с
# теми же корнями данные не сбрасывает. По образцу scripts/e2e-plugins.sh.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"

PORT="${PORT:-18081}"
DATA="build/e2e-dbreset-data"
LIB_B="build/e2e-dbreset-lib-b"
LOG_A="build/e2e-dbreset-a.log"
LOG_B="build/e2e-dbreset-b.log"
LOG_B2="build/e2e-dbreset-b2.log"
TOKEN='Authorization: Bearer musicbox-dev'
BASE="http://127.0.0.1:$PORT"
RESET_MARKER="[info] library roots changed: database reset"

SERVER_PID=""
stop() {
    if [ -n "$SERVER_PID" ]; then
        kill "$SERVER_PID" 2>/dev/null || true
        wait "$SERVER_PID" 2>/dev/null || true
        SERVER_PID=""
    fi
}
trap stop EXIT

start() {
    local library="$1" log="$2"
    ./build/server/musicbox-server --library "$library" --data "$DATA" \
        --plugins build/e2e-dbreset-plugins --staging build/e2e-dbreset-staging \
        --no-watch --port "$PORT" > "$log" 2>&1 &
    SERVER_PID=$!
    for _ in $(seq 1 100); do
        curl -sf "$BASE/api/v1/healthz" >/dev/null && return 0
        sleep 0.2
    done
    echo "FAIL: server did not start ($library)"
    cat "$log"
    exit 1
}

expect_contains() {
    case "$1" in *"$2"*) ;; *)
        echo "FAIL: expected '$2' in: $1"; exit 1 ;; esac
}
expect_not_contains() {
    case "$1" in *"$2"*)
        echo "FAIL: unexpected '$2' in: $1"; exit 1 ;; esac
}

[ -x build/server/musicbox-server ] || { echo "FAIL: build/server/musicbox-server not built"; exit 1; }
[ -d tests/fixtures/music ] || scripts/make-fixtures.sh >/dev/null

rm -rf "$DATA" "$LIB_B"
mkdir -p "$LIB_B"
# B — вторая папка с другим треком (копия фикстуры; «Alpha» в ней нет).
cp "tests/fixtures/music/Other Artist/03-gamma.mp3" "$LIB_B/01-e2e-b.mp3"

echo "== A: первый запуск без ключа library.roots (REMARK-3-D)"
start tests/fixtures/music "$LOG_A"
if grep -qF "$RESET_MARKER" "$LOG_A"; then
    echo "FAIL: first run must not reset the database"; cat "$LOG_A"; exit 1
fi
TRACKS_A=$(curl -fsS -H "$TOKEN" "$BASE/api/v1/library/tracks")
expect_contains "$TRACKS_A" '"title":"Alpha"'
PROFILE_PATCH=$(curl -fsS -X PATCH -H "$TOKEN" -H 'Content-Type: application/json' \
    -d '{"display_name":"E2E Owner"}' "$BASE/api/v1/profile")
expect_contains "$PROFILE_PATCH" 'E2E Owner'
stop
echo "A: Alpha indexed, profile display_name saved"

echo "== B: смена --library при той же --data (REMARK-3-A/C)"
start "$LIB_B" "$LOG_B"
if ! grep -qF "$RESET_MARKER" "$LOG_B"; then
    echo "FAIL: expected '$RESET_MARKER' in log"; cat "$LOG_B"; exit 1
fi
TRACKS_B=$(curl -fsS -H "$TOKEN" "$BASE/api/v1/library/tracks")
expect_contains "$TRACKS_B" '"title":"Gamma"'
expect_not_contains "$TRACKS_B" '"title":"Alpha"'
PROFILE_GET=$(curl -fsS -H "$TOKEN" "$BASE/api/v1/profile")
expect_contains "$PROFILE_GET" '"display_name":"E2E Owner"'
stop
echo "B: old tracks gone, only B indexed, profile survived reset"

echo "== B повторно: те же корни — без сброса (REMARK-3-B)"
start "$LIB_B" "$LOG_B2"
if grep -qF "$RESET_MARKER" "$LOG_B2"; then
    echo "FAIL: same library roots must not reset the database"; cat "$LOG_B2"; exit 1
fi
TRACKS_B2=$(curl -fsS -H "$TOKEN" "$BASE/api/v1/library/tracks")
expect_contains "$TRACKS_B2" '"title":"Gamma"'
expect_not_contains "$TRACKS_B2" '"title":"Alpha"'
stop
echo "B2: same roots kept the indexed library (no reset)"

echo "OK"
