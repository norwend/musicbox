#!/usr/bin/env bash
# E2E BUG-17: обрыв клиентом HTTP-стрима (Broken pipe) не роняет сервер.
#
# Сценарий владельца: клиент (AVPlayer) обрывает соединение посреди ответа —
# сервер не должен падать в idle со std::terminate. Скрипт стартует сервер на
# свободном порту, 10 раз обрывает запрос стрима убийством curl через ~0.2 c и
# затем проверяет, что процесс жив, /healthz отвечает 200, а в stderr сервера
# нет `terminate called`/`std::terminate`.
#
# Требует собранный сервер: ./build/server/musicbox-server.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"

PORT="${PORT:-$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1]); s.close()')}"
DATA="build/e2e-abort-data"
LOG="build/e2e-abort.log"
TOKEN="Authorization: Bearer musicbox-dev"
ABORTS=10

SERVER_PID=""
stop() {
    if [ -n "$SERVER_PID" ]; then
        kill "$SERVER_PID" 2>/dev/null || true
        wait "$SERVER_PID" 2>/dev/null || true
        SERVER_PID=""
    fi
}
fail() {
    echo "FAIL: $*"
    if [ -f "$LOG" ]; then tail -30 "$LOG" || true; fi
    exit 1
}
trap stop EXIT

[ -x ./build/server/musicbox-server ] \
    || fail "нет ./build/server/musicbox-server (сначала собери сервер)"
[ -d tests/fixtures/music ] || scripts/make-fixtures.sh >/dev/null

rm -rf "$DATA"
echo "== старт сервера на свободном порту $PORT"
./build/server/musicbox-server --library tests/fixtures/music --data "$DATA" \
    --port "$PORT" > "$LOG" 2>&1 &
SERVER_PID=$!

for _ in $(seq 1 100); do
    curl -sf -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/healthz" >/dev/null && break
    sleep 0.2
done
curl -sf -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/healthz" >/dev/null \
    || fail "сервер не стартовал на порту $PORT"

# id — из /library/tracks; берём самый длинный трек, чтобы 2 МБ диапазона не
# влезли в сокетный буфер и обрыв гарантированно приходился на середину записи.
TRACK_ID=$(curl -sf -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/library/tracks" \
    | python3 -c 'import json,sys; items=json.load(sys.stdin)["items"]; print(max(items, key=lambda t: t.get("duration") or 0)["id"] if items else "")')
[ -n "$TRACK_ID" ] || fail "в /library/tracks нет треков (фикстуры не просканировались)"
STREAM_URL="http://127.0.0.1:$PORT/api/v1/tracks/$TRACK_ID/stream"
echo "== обрывы стрима: track=$TRACK_ID, $ABORTS раз curl -r 0-2000000, kill через 0.2 c"
for i in $(seq 1 "$ABORTS"); do
    curl -s --max-time 1 --limit-rate 64k -r 0-2000000 -H "$TOKEN" \
        "$STREAM_URL" -o /dev/null &
    CURL_PID=$!
    sleep 0.2
    kill "$CURL_PID" 2>/dev/null || true
    wait "$CURL_PID" 2>/dev/null || true
done

echo "== проверки после обрывов"
kill -0 "$SERVER_PID" 2>/dev/null || fail "процесс сервера умер после $ABORTS обрывов стрима"
HEALTH_CODE=$(curl -s -o /dev/null -w '%{http_code}' -H "$TOKEN" \
    "http://127.0.0.1:$PORT/api/v1/healthz")
[ "$HEALTH_CODE" = "200" ] || fail "GET /healthz после обрывов вернул $HEALTH_CODE (ожидалось 200)"
if grep -qE 'terminate called|std::terminate' "$LOG"; then
    fail "в stderr сервера есть terminate called/std::terminate"
fi

echo "OK (сервер пережил $ABORTS обрывов стрима: healthz 200, процесс жив, terminate не было)"
