#!/usr/bin/env bash
# E2E ASYNC-3/ASYNC-5: сервер с ограниченным пулом потоков.
#   1) 50 параллельных GET /api/v1/library/albums — ВСЕ отвечают 200 (сервер жив).
#   2) 3 параллельных стрима (Range 0-100000) + 10 API-вызовов — каждый API-вызов
#      укладывается в < 5 c (медиа не блокирует API).
# Пул стартует с --threads 8: проверяется CLI-переопределение размера API-пула.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"

PORT="${PORT:-18083}"
DATA="build/e2e-concurrency-data"
LOG="build/e2e-concurrency.log"
CODES_DIR="build/e2e-concurrency-codes"
BASE="http://127.0.0.1:$PORT"
THREADS="${THREADS:-8}"

SERVER_PID=""
stop() {
    if [ -n "$SERVER_PID" ]; then
        kill "$SERVER_PID" 2>/dev/null || true
        wait "$SERVER_PID" 2>/dev/null || true
        SERVER_PID=""
    fi
}
trap stop EXIT

[ -x build/server/musicbox-server ] || { echo "FAIL: build/server/musicbox-server not built"; exit 1; }
[ -d tests/fixtures/music ] || scripts/make-fixtures.sh >/dev/null

rm -rf "$DATA" "$CODES_DIR"
mkdir -p "$CODES_DIR"
./build/server/musicbox-server --library tests/fixtures/music --data "$DATA" \
    --no-watch --no-auth --port "$PORT" --threads "$THREADS" > "$LOG" 2>&1 &
SERVER_PID=$!
for _ in $(seq 1 100); do
    curl -sf "$BASE/api/v1/healthz" >/dev/null && break
    sleep 0.2
done
curl -sf "$BASE/api/v1/healthz" >/dev/null || { echo "FAIL: server did not start"; cat "$LOG"; exit 1; }
grep -q "http pool: api threads=$THREADS" "$LOG" || {
    echo "FAIL: --threads не применился"; cat "$LOG"; exit 1
}

echo "== ASYNC-3: 50 параллельных GET /api/v1/library/albums"
pids=()
for i in $(seq 1 50); do
    (
        # shellcheck disable=SC2034
        code=$(curl -s -o /dev/null -w '%{http_code}' --max-time 30 \
            "$BASE/api/v1/library/albums")
        printf '%s\n' "$code" > "$CODES_DIR/$i"
    ) &
    pids+=("$!")
done
for pid in "${pids[@]}"; do wait "$pid"; done

total=$(cat "$CODES_DIR"/* | wc -l)
bad=$(cat "$CODES_DIR"/* | grep -cv '^200$' || true)
if [ "$total" -ne 50 ] || [ "$bad" -ne 0 ]; then
    echo "FAIL: ожидались 50 кодов 200, получено $total ответов, не-200: $bad"
    cat "$CODES_DIR"/* | sort | uniq -c
    cat "$LOG"
    exit 1
fi
echo "OK: 50/50 → 200"

echo "== ASYNC-5: 3 стрима параллельно + 10 API-вызовов (< 5 c)"
TRACK_ID=$(curl -fsS "$BASE/api/v1/library/tracks" | python3 -c '
import json, sys
items = json.load(sys.stdin)["items"]
if not items:
    raise SystemExit("empty fixture library")
print(items[0]["id"])')
stream_pids=()
for _ in 1 2 3; do
    curl -s -r 0-100000 -o /dev/null --max-time 30 \
        "$BASE/api/v1/tracks/$TRACK_ID/stream" &
    stream_pids+=("$!")
done
sleep 0.5

for i in $(seq 1 10); do
    result=$(curl -s -o /dev/null -w '%{http_code} %{time_total}' --max-time 10 \
        "$BASE/api/v1/library/albums")
    code="${result%% *}"
    seconds="${result##* }"
    if [ "$code" != "200" ]; then
        echo "FAIL: API-вызов $i вернул $code при стримах"; cat "$LOG"; exit 1
    fi
    if ! awk -v t="$seconds" 'BEGIN { exit !(t < 5.0) }'; then
        echo "FAIL: API-вызов $i занял ${seconds}s при стримах (>= 5 c)"; cat "$LOG"; exit 1
    fi
done
for pid in "${stream_pids[@]}"; do wait "$pid" || true; done
echo "OK: 10/10 API-вызовов < 5 c при 3 параллельных стримах"

echo "PASS: ASYNC-3/ASYNC-5 concurrency"
