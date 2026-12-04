#!/usr/bin/env bash
# E2E: реестр аддонов, импорт через staging, обогащение метаданных (MusicBrainz stub),
# персистентность состояния аддонов между рестартами.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"

PORT="${PORT:-18081}"
MB_PORT="${MB_PORT:-18090}"
DATA="build/plugin-data"
LOG="build/plugin-server.log"

echo "== build addons"
make -C server/plugins/examples/mock >/dev/null
make -C server/plugins/examples/fixtures >/dev/null
mkdir -p build/plugins
cp server/plugins/examples/mock/build/libmock_addon.so build/plugins/
cp server/plugins/examples/fixtures/build/libfixtures_addon.so build/plugins/

[ -d tests/fixtures/music ] || scripts/make-fixtures.sh >/dev/null

echo "== MusicBrainz stub"
mkdir -p build/mb-stub/ws/2/recording
cat > build/mb-stub/ws/2/recording/index.html <<'JSON'
{"recordings":[{"id":"stub-mbid-1","title":"Alpha (stub)","score":100,"artist-credit":[{"name":"Test Artist"}],"releases":[{"title":"Test Album","date":"2020-05-01"}]}]}
JSON
python3 -m http.server "$MB_PORT" --directory build/mb-stub > build/mb-stub.log 2>&1 &
STUB_PID=$!

SERVER_PID=""
start() {
    ./build/server/musicbox-server --library tests/fixtures/music --data "$DATA" \
        --plugins build/plugins --port "$PORT" \
        --musicbrainz-url "http://127.0.0.1:$MB_PORT" > "$LOG" 2>&1 &
    SERVER_PID=$!
    for _ in $(seq 1 100); do
        curl -sf "http://127.0.0.1:$PORT/api/v1/healthz" >/dev/null && return 0
        sleep 0.2
    done
    echo "FAIL: server did not start"; cat "$LOG"; exit 1
}
stop() {
    if [ -n "$SERVER_PID" ]; then
        kill "$SERVER_PID" 2>/dev/null || true
        wait "$SERVER_PID" 2>/dev/null || true
        SERVER_PID=""
    fi
    if [ -n "$STUB_PID" ]; then
        kill "$STUB_PID" 2>/dev/null || true
        wait "$STUB_PID" 2>/dev/null || true
        STUB_PID=""
    fi
}
trap stop EXIT

rm -rf "$DATA"
TOKEN="Authorization: Bearer musicbox-dev"

start

echo "== providers"
PROVIDERS=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/providers")
echo "$PROVIDERS"
case "$PROVIDERS" in
    *'"org.musicbox.example.mock"'*) ;;
    *) echo "FAIL: mock addon not registered"; exit 1 ;;
esac

echo "== enable"
ENABLED=$(curl -s -X PATCH -H "$TOKEN" -H 'Content-Type: application/json' \
    -d '{"enabled":true}' "http://127.0.0.1:$PORT/api/v1/providers/org.musicbox.example.mock")
echo "$ENABLED"
case "$ENABLED" in
    *'"enabled":true'*) ;;
    *) echo "FAIL: enable"; exit 1 ;;
esac

echo "== search through addon"
SEARCH=$(curl -s -X POST -H "$TOKEN" -H 'Content-Type: application/json' \
    -d '{"query":"mock rock"}' "http://127.0.0.1:$PORT/api/v1/providers/org.musicbox.example.mock/search")
echo "$SEARCH"
case "$SEARCH" in
    *'mock-album-1'*) ;;
    *) echo "FAIL: addon search"; exit 1 ;;
esac

echo "== import job"
JOB=$(curl -s -X POST -H "$TOKEN" -H 'Content-Type: application/json' \
    -d '{"source":"org.musicbox.example.mock","params":{"url":"https://example.invalid/album"}}' \
    "http://127.0.0.1:$PORT/api/v1/import")
echo "$JOB"
JOB_ID=$(printf '%s' "$JOB" | sed -n 's/.*"id"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p')
[ -n "$JOB_ID" ] || { echo "FAIL: no job id"; exit 1; }

STATE=""
for _ in $(seq 1 100); do
    STATE=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/jobs/$JOB_ID")
    case "$STATE" in
        *'"status":"done"'*) break ;;
        *'"status":"failed"'*) echo "$STATE"; echo "FAIL: job failed"; exit 1 ;;
    esac
    sleep 0.1
done
echo "$STATE"
case "$STATE" in
    *'mock-album-1'*) ;;
    *) echo "FAIL: job result"; exit 1 ;;
esac

echo "== staging import via fixtures addon"
mkdir -p build/plugin-fixtures-src
cp "tests/fixtures/music/Test Artist/Test Album/01-alpha.flac" build/plugin-fixtures-src/
FJOB=$(curl -s -X POST -H "$TOKEN" -H 'Content-Type: application/json' \
    -d "{\"source\":\"org.musicbox.example.fixtures\",\"params\":{\"source_dir\":\"$PWD/build/plugin-fixtures-src\"}}" \
    "http://127.0.0.1:$PORT/api/v1/import")
echo "$FJOB"
FJOB_ID=$(printf '%s' "$FJOB" | sed -n 's/.*"id"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p')
[ -n "$FJOB_ID" ] || { echo "FAIL: no fixtures job id"; exit 1; }

FSTATE=""
for _ in $(seq 1 100); do
    FSTATE=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/jobs/$FJOB_ID")
    case "$FSTATE" in
        *'"status":"done"'*) break ;;
        *'"status":"failed"'*) echo "$FSTATE"; echo "FAIL: fixtures job failed"; exit 1 ;;
    esac
    sleep 0.1
done
echo "$FSTATE"
case "$FSTATE" in
    *'"imported":1'*) ;;
    *) echo "FAIL: staging import did not add a track"; exit 1 ;;
esac
ALBUM=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/library/albums/1")
case "$ALBUM" in
    *'"track_count":3'*) ;;
    *) echo "$ALBUM"; echo "FAIL: album should now have 3 tracks (staging import)"; exit 1 ;;
esac

echo "== metadata enrich (MusicBrainz stub)"
EJOB=$(curl -s -X POST -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/tracks/1/enrich")
echo "$EJOB"
EJOB_ID=$(printf '%s' "$EJOB" | sed -n 's/.*"id"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p')
[ -n "$EJOB_ID" ] || { echo "FAIL: no enrich job id"; exit 1; }

ESTATE=""
for _ in $(seq 1 100); do
    ESTATE=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/jobs/$EJOB_ID")
    case "$ESTATE" in
        *'"status":"done"'*) break ;;
        *'"status":"failed"'*) echo "$ESTATE"; echo "FAIL: enrich job failed"; exit 1 ;;
    esac
    sleep 0.1
done
echo "$ESTATE"
case "$ESTATE" in
    *'stub-mbid-1'*) ;;
    *) echo "FAIL: enrich candidates missing stub recording"; exit 1 ;;
esac

echo "== persistence after restart"
stop
start
PROVIDERS2=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/providers")
echo "$PROVIDERS2"
case "$PROVIDERS2" in
    *'"enabled":true'*) ;;
    *) echo "FAIL: enabled state not persisted"; exit 1 ;;
esac

echo "PLUGINS E2E OK"
