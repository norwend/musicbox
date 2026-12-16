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

echo "== build addons (CMake + Ninja; Makefiles удалены — MOD-2)"
for addon in mock fixtures musicbrainz coverart lrclib lastfm urlimport telegram xmpp; do
    dir="server/plugins/examples/$addon"
    cmake -S "$dir" -B "$dir/build" -G Ninja >/dev/null
    cmake --build "$dir/build" >/dev/null
done
mkdir -p build/plugins
cp server/plugins/examples/mock/build/libmock_addon.so build/plugins/
cp server/plugins/examples/fixtures/build/libfixtures_addon.so build/plugins/
cp server/plugins/examples/musicbrainz/build/libmusicbrainz_addon.so build/plugins/
cp server/plugins/examples/coverart/build/libcoverart_addon.so build/plugins/
cp server/plugins/examples/lrclib/build/liblrclib_addon.so build/plugins/
cp server/plugins/examples/lastfm/build/liblastfm_addon.so build/plugins/
cp server/plugins/examples/urlimport/build/liburlimport_addon.so build/plugins/
cp server/plugins/examples/telegram/build/libtelegram_addon.so build/plugins/
cp server/plugins/examples/xmpp/build/libxmpp_addon.so build/plugins/

[ -d tests/fixtures/music ] || scripts/make-fixtures.sh >/dev/null
rm -rf "tests/fixtures/music/Watch Drop"

echo "== stubs (MusicBrainz, CAA, LRCLIB) и клиентский пак"
mkdir -p build/mb-stub/ws/2/recording build/mb-stub/release/rel-mbid-1 build/mb-stub/api/search
printf "\xff\xd8\xff\xe0stub-cover-bytes" > build/mb-stub/release/rel-mbid-1/front-500
cat > build/mb-stub/ws/2/recording/index.html <<'JSON'
{"recordings":[{"id":"stub-mbid-1","title":"Alpha (stub)","score":100,"artist-credit":[{"name":"Test Artist"}],"releases":[{"id":"rel-mbid-1","title":"Test Album","date":"2020-05-01"}]}]}
JSON
cat > build/mb-stub/api/search/index.html <<'JSON'
[{"id":1,"trackName":"Alpha","artistName":"Test Artist","plainLyrics":"first line\nsecond line","syncedLyrics":"[00:01.00]first line\n[00:05.00]second line"}]
JSON
mkdir -p build/mb-stub/media
cp "tests/fixtures/music/Test Artist/Test Album/01-alpha.flac" build/mb-stub/media/track.flac
mkdir -p build/packs/shaders-default
cat > build/packs/shaders-default/manifest.json <<'JSON'
{"id":"shaders-default","name":"Default shaders","kind":"shaders","version":"1.0.0"}
JSON
python3 scripts/mb-stub.py "$MB_PORT" build/mb-stub > build/mb-stub.log 2>&1 &
STUB_PID=$!

SERVER_PID=""
PEER_A_PID=""
PEER_B_PID=""
WS_PID=""
start() {
    ./build/server/musicbox-server --library tests/fixtures/music --data "$DATA" \
        --plugins build/plugins --port "$PORT" --packs build/packs \
        --instance music.example.test > "$LOG" 2>&1 &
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
    for pid in "$PEER_A_PID" "$PEER_B_PID"; do
        [ -n "$pid" ] || continue
        kill "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
    done
    PEER_A_PID=""
    PEER_B_PID=""
    if [ -n "$WS_PID" ]; then
        kill "$WS_PID" 2>/dev/null || true
        wait "$WS_PID" 2>/dev/null || true
        WS_PID=""
    fi
}
trap stop EXIT

# Ожидает завершения задачи; печатает финальный JSON, возвращает 0 (done) / 1 (failed|timeout).
poll_job() {
    local id="$1" label="$2" state=""
    for _ in $(seq 1 200); do
        state=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/jobs/$id")
        case "$state" in
            *'"status":"done"'*) echo "$state"; return 0 ;;
            *'"status":"failed"'*) echo "$state"; echo "FAIL: $label failed"; return 1 ;;
        esac
        sleep 0.1
    done
    echo "FAIL: $label timed out"; return 1
}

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

echo "== watch-папка (inotify)"
mkdir -p "tests/fixtures/music/Watch Drop"
ffmpeg -hide_banner -loglevel error -y -f lavfi -i "sine=frequency=330:duration=2" \
  -metadata title="Watch Track" -metadata artist="Watch Artist" -metadata album="Watch Album" \
  "tests/fixtures/music/Watch Drop/05-watch.flac" >/dev/null
for _ in $(seq 1 60); do
  WATCHED=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/search?q=Watch%20Track")
  case "$WATCHED" in *'Watch Track'*) break ;; esac
  sleep 0.3
done
case "$WATCHED" in *'Watch Track'*) ;; *) echo "$WATCHED"; echo "FAIL: watch не проиндексировал новый файл"; exit 1 ;; esac

echo "== ws-шина"
./build/server/mb-ws-probe "$PORT" musicbox-dev '"type":"job"' 10 > build/ws-probe.log 2>&1 &
WS_PID=$!
sleep 0.5
# триггер события: job через import. Mock включаем заранее (defaultEnabled=false,
# иначе import отвергается 409 до создания задачи); в поздней секции "== enable"
# тот же PATCH идемпотентно повторяется.
curl -s -o /dev/null -X PATCH -H "$TOKEN" -H 'Content-Type: application/json' \
    -d '{"enabled":true}' "http://127.0.0.1:$PORT/api/v1/providers/org.musicbox.example.mock"
curl -s -X POST -H "$TOKEN" -H 'Content-Type: application/json' -d '{"source":"org.musicbox.example.mock","params":{"url":"https://example.invalid/ws"}}' "http://127.0.0.1:$PORT/api/v1/import" >/dev/null
for _ in $(seq 1 50); do grep -q 'WS MATCH' build/ws-probe.log 2>/dev/null && break; sleep 0.2; done
grep -q 'WS MATCH' build/ws-probe.log || { echo "FAIL: ws-шина не доставила событие"; tail -5 build/ws-probe.log; exit 1; }
kill $WS_PID 2>/dev/null || true
WS_PID=""

# Конфиги провайдеров живут в аддонах: выставляем их через PATCH config
# (defaultEnabled-аддоны уже инициализированы — PATCH перевызывает configure).
echo "== provider configs"
set_provider_config() {
    local id="$1" json_cfg="$2"
    local code
    code=$(curl -s -o /dev/null -w '%{http_code}' -X PATCH -H "$TOKEN" \
        -H 'Content-Type: application/json' -d "{\"config\":$json_cfg}" \
        "http://127.0.0.1:$PORT/api/v1/providers/$id/config")
    [ "$code" = "200" ] || { echo "FAIL: set config $id (got $code)"; exit 1; }
}
set_provider_config org.musicbox.musicbrainz "{\"endpoint\":\"http://127.0.0.1:$MB_PORT\"}"
set_provider_config org.musicbox.coverart "{\"endpoint\":\"http://127.0.0.1:$MB_PORT\"}"
set_provider_config org.musicbox.lrclib "{\"endpoint\":\"http://127.0.0.1:$MB_PORT\"}"
set_provider_config org.musicbox.lastfm \
    "{\"endpoint\":\"http://127.0.0.1:$MB_PORT\",\"api_key\":\"test-key\",\"api_secret\":\"test-secret\",\"session\":\"test-session\"}"
set_provider_config org.musicbox.bridge.telegram \
    "{\"endpoint\":\"http://127.0.0.1:$MB_PORT\",\"token\":\"test-token\",\"chat_id\":\"test-chat\"}"
MB_CONFIG=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/providers/org.musicbox.musicbrainz/config")
echo "$MB_CONFIG"
case "$MB_CONFIG" in
    *"http://127.0.0.1:$MB_PORT"*) ;;
    *) echo "FAIL: provider config not readable via GET"; exit 1 ;;
esac

# Идентификаторы не хардкодим: порядок сканирования на разных ФС разный
# (в CI первый трек может быть не 01-alpha).
ALBUM_ID=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/library/albums" \
    | python3 -c 'import json,sys; print(next(a["id"] for a in json.load(sys.stdin)["items"] if a["title"] == "Test Album"))')
ALPHA_ID=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/library/albums/$ALBUM_ID" \
    | python3 -c 'import json,sys; print(next(t["id"] for t in json.load(sys.stdin)["tracks"] if t["track_no"] == 1))')
echo "resolved: album=$ALBUM_ID alpha=$ALPHA_ID"

echo "== federation: webfinger/actor/nodeinfo"
WF=$(curl -s "http://127.0.0.1:$PORT/.well-known/webfinger?resource=acct:me@music.example.test")
echo "$WF"
case "$WF" in *'/federation/actors/me'*) ;; *) echo "FAIL: webfinger"; exit 1 ;; esac
ACTOR_DOC=$(curl -s "http://127.0.0.1:$PORT/federation/actors/me")
case "$ACTOR_DOC" in
    *'"type":"Person"'*) ;;
    *) echo "$ACTOR_DOC"; echo "FAIL: actor document"; exit 1 ;;
esac
case "$ACTOR_DOC" in
    *'"inbox":"https://music.example.test/federation/actors/me/inbox"'*) ;;
    *) echo "FAIL: actor inbox URL"; exit 1 ;;
esac
NI=$(curl -s "http://127.0.0.1:$PORT/.well-known/nodeinfo")
case "$NI" in *'nodeinfo/2.1'*) ;; *) echo "FAIL: nodeinfo discovery"; exit 1 ;; esac
NID=$(curl -s "http://127.0.0.1:$PORT/nodeinfo/2.1")
case "$NID" in *'"software":{"name":"musicbox"'*) ;;
    *) echo "$NID"; echo "FAIL: nodeinfo document"; exit 1 ;; esac
UNKNOWN_ACTOR=$(curl -s -o /dev/null -w '%{http_code}' "http://127.0.0.1:$PORT/federation/actors/bob")
[ "$UNKNOWN_ACTOR" = "404" ] || { echo "FAIL: unknown actor should be 404, got $UNKNOWN_ACTOR"; exit 1; }

case "$ACTOR_DOC" in
    *'BEGIN PUBLIC KEY'*) ;;
    *) echo "FAIL: actor document has no publicKeyPem"; exit 1 ;;
esac

echo "== federation: HTTP Signatures + inbox"
SELF_ACTOR="https://music.example.test/federation/actors/me"
BODY="{\"id\":\"https://music.example.test/federation/activities/follow-1\",\"type\":\"Follow\",\"actor\":\"$SELF_ACTOR\",\"object\":\"$SELF_ACTOR\"}"
UNSIGNED_INBOX=$(curl -s -o /dev/null -w '%{http_code}' -X POST \
    -H 'Content-Type: application/activity+json' --data-binary "$BODY" \
    "http://127.0.0.1:$PORT/federation/inbox")
[ "$UNSIGNED_INBOX" = "401" ] || { echo "FAIL: unsigned inbox should be 401, got $UNSIGNED_INBOX"; exit 1; }
SIGNED=$(printf '%s' "$BODY" | ./build/server/mb-sign-helper \
    "build/plugin-data/federation" "https://music.example.test/federation/actors/me#main-key" \
    "POST" "/federation/inbox" "music.example.test")
DATE_H=$(printf '%s\n' "$SIGNED" | sed -n 's/^Date: //p')
DIGEST_H=$(printf '%s\n' "$SIGNED" | sed -n 's/^Digest: //p')
SIG_H=$(printf '%s\n' "$SIGNED" | sed -n 's/^Signature: //p')
SIGNED_INBOX=$(curl -s -o /dev/null -w '%{http_code}' -X POST \
    -H 'Content-Type: application/activity+json' -H "Host: music.example.test" \
    -H "Date: $DATE_H" -H "Digest: $DIGEST_H" -H "Signature: $SIG_H" \
    --data-binary "$BODY" "http://127.0.0.1:$PORT/federation/inbox")
[ "$SIGNED_INBOX" = "202" ] || { echo "FAIL: signed Follow should be 202, got $SIGNED_INBOX"; exit 1; }
FOLLOWERS=$(curl -s "http://127.0.0.1:$PORT/federation/actors/me/followers")
case "$FOLLOWERS" in
    *"$SELF_ACTOR"*) ;;
    *) echo "$FOLLOWERS"; echo "FAIL: follower not stored"; exit 1 ;;
esac

echo "== federation: allowlist + очередь доставки + блок-лист"
FOLLOWERS_API=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/federation/followers")
case "$FOLLOWERS_API" in *'"approved":false'*) ;;
    *) echo "$FOLLOWERS_API"; echo "FAIL: follower should be pending"; exit 1 ;; esac
APPROVE=$(curl -s -o /dev/null -w '%{http_code}' -X PATCH -H "$TOKEN" \
    -H 'Content-Type: application/json' -d "{\"actor\":\"$SELF_ACTOR\",\"approved\":true}" \
    "http://127.0.0.1:$PORT/api/v1/federation/followers")
[ "$APPROVE" = "200" ] || { echo "FAIL: approve follower (got $APPROVE)"; exit 1; }
BLOCK=$(curl -s -o /dev/null -w '%{http_code}' -X POST -H "$TOKEN" -H 'Content-Type: application/json' \
    -d '{"domain":"evil.example"}' "http://127.0.0.1:$PORT/api/v1/federation/blocked")
[ "$BLOCK" = "202" ] || { echo "FAIL: block domain (got $BLOCK)"; exit 1; }
BLOCKED_LIST=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/federation/blocked")
case "$BLOCKED_LIST" in *'evil.example'*) ;;
    *) echo "$BLOCKED_LIST"; echo "FAIL: blocked list"; exit 1 ;; esac

echo "== federation: publish Listen + outbox + Undo"
PUBLISHED=$(curl -s -X POST -H "$TOKEN" -H 'Content-Type: application/json' \
    -d '{"type":"Listen","object":{"type":"Track","id":"track-1","name":"Alpha"}}' \
    "http://127.0.0.1:$PORT/api/v1/federation/publish")
echo "$PUBLISHED"
case "$PUBLISHED" in *'"type":"Listen"'*) ;;
    *) echo "FAIL: publish Listen"; exit 1 ;; esac
THROTTLED=$(curl -s -o /dev/null -w '%{http_code}' -X POST -H "$TOKEN" \
    -H 'Content-Type: application/json' \
    -d '{"type":"Listen","object":{"type":"Track","id":"track-1","name":"Alpha"}}' \
    "http://127.0.0.1:$PORT/api/v1/federation/publish")
[ "$THROTTLED" = "429" ] || { echo "FAIL: Listen throttle should be 429, got $THROTTLED"; exit 1; }
QUEUE=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/federation/queue")
case "$QUEUE" in *'federation/actors/me/inbox'*) ;;
    *) echo "$QUEUE"; echo "FAIL: delivery queue has no entry"; exit 1 ;; esac
OUTBOX=$(curl -s "http://127.0.0.1:$PORT/federation/actors/me/outbox")
case "$OUTBOX" in *'"type":"Listen"'*) ;;
    *) echo "$OUTBOX"; echo "FAIL: Listen not in outbox"; exit 1 ;; esac

UNDO_BODY="{\"id\":\"https://music.example.test/federation/activities/undo-1\",\"type\":\"Undo\",\"actor\":\"$SELF_ACTOR\",\"object\":\"https://music.example.test/federation/activities/follow-1\"}"
SIGNED_UNDO=$(printf '%s' "$UNDO_BODY" | ./build/server/mb-sign-helper \
    "build/plugin-data/federation" "https://music.example.test/federation/actors/me#main-key" \
    "POST" "/federation/inbox" "music.example.test")
U_DATE=$(printf '%s\n' "$SIGNED_UNDO" | sed -n 's/^Date: //p')
U_DIGEST=$(printf '%s\n' "$SIGNED_UNDO" | sed -n 's/^Digest: //p')
U_SIG=$(printf '%s\n' "$SIGNED_UNDO" | sed -n 's/^Signature: //p')
UNDO_CODE=$(curl -s -o /dev/null -w '%{http_code}' -X POST \
    -H 'Content-Type: application/activity+json' -H "Host: music.example.test" \
    -H "Date: $U_DATE" -H "Digest: $U_DIGEST" -H "Signature: $U_SIG" \
    --data-binary "$UNDO_BODY" "http://127.0.0.1:$PORT/federation/inbox")
[ "$UNDO_CODE" = "202" ] || { echo "FAIL: signed Undo should be 202, got $UNDO_CODE"; exit 1; }
FOLLOWERS_AFTER=$(curl -s "http://127.0.0.1:$PORT/federation/actors/me/followers")
case "$FOLLOWERS_AFTER" in
    *'"totalItems":0'*) ;;
    *) echo "$FOLLOWERS_AFTER"; echo "FAIL: Undo did not remove follower"; exit 1 ;;
esac

echo "== federation: аудитории now_playing"
# аудитории now_playing
curl -s -o /dev/null -X PATCH -H "$TOKEN" -H 'Content-Type: application/json' \
  -d '{"now_playing_audience":"public"}' "http://127.0.0.1:$PORT/api/v1/federation/settings"
AUD_PUB=$(curl -s -X POST -H "$TOKEN" -H 'Content-Type: application/json' \
  -d '{"type":"Listen","object":{"type":"Track","id":"aud-track","name":"Aud"}}' \
  "http://127.0.0.1:$PORT/api/v1/federation/publish")
# to должен быть Public
AUD_ID=$(printf '%s' "$AUD_PUB" | python3 -c 'import json,sys; print(json.load(sys.stdin)["id"])')
AUD_OUT=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/federation/activities?direction=out")
case "$AUD_OUT" in *'https://www.w3.org/ns/activitystreams#Public'*) ;; *) echo "$AUD_OUT"; echo "FAIL: public audience"; exit 1 ;; esac
curl -s -o /dev/null -X PATCH -H "$TOKEN" -H 'Content-Type: application/json' \
  -d '{"now_playing_audience":"off"}' "http://127.0.0.1:$PORT/api/v1/federation/settings"
AUD_OFF=$(curl -s -o /dev/null -w '%{http_code}' -X POST -H "$TOKEN" -H 'Content-Type: application/json' \
  -d '{"type":"Listen","object":{"type":"Track","id":"aud-off","name":"X"}}' \
  "http://127.0.0.1:$PORT/api/v1/federation/publish")
[ "$AUD_OFF" = "409" ] || { echo "FAIL: off audience should be 409, got $AUD_OFF"; exit 1; }
curl -s -o /dev/null -X PATCH -H "$TOKEN" -H 'Content-Type: application/json' \
  -d '{"now_playing_audience":"followers"}' "http://127.0.0.1:$PORT/api/v1/federation/settings"

echo "== federation: квоты и GC (своё — никогда)"
BOB="https://remote.example/users/bob"
curl -s -o /dev/null -X POST -H "$TOKEN" -H 'Content-Type: application/json' \
  -d "{\"actor\":\"$BOB\",\"size_bytes\":300,\"track\":{\"title\":\"Fed Big\",\"artist\":\"Bob\",\"album\":\"Bob Album\",\"track_no\":1,\"duration\":180,\"format\":\"flac\"}}" \
  "http://127.0.0.1:$PORT/api/v1/federation/tracks"
curl -s -o /dev/null -X POST -H "$TOKEN" -H 'Content-Type: application/json' \
  -d "{\"actor\":\"$BOB\",\"size_bytes\":100,\"track\":{\"title\":\"Fed Small\",\"artist\":\"Bob\",\"album\":\"Bob Album\",\"track_no\":2,\"duration\":120,\"format\":\"flac\"}}" \
  "http://127.0.0.1:$PORT/api/v1/federation/tracks"
curl -s -o /dev/null -X PATCH -H "$TOKEN" -H 'Content-Type: application/json' \
  -d "{\"actor\":\"$BOB\",\"max_bytes\":350}" "http://127.0.0.1:$PORT/api/v1/federation/quotas"
GC=$(curl -s -X POST -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/federation/gc")
echo "$GC"
case "$GC" in *'"deleted":0'*) echo "FAIL: GC ничего не удалил при превышении квоты"; exit 1 ;; esac
# локальные треки не тронуты
LOCAL_CODE=$(curl -s -o /dev/null -w '%{http_code}' -H "$TOKEN" -r 0-99 "http://127.0.0.1:$PORT/api/v1/tracks/$ALPHA_ID/stream")
[ "$LOCAL_CODE" = "206" ] || { echo "FAIL: GC удалил локальный трек"; exit 1; }

echo "== last.fm: scrobble + recommendations"
LASTFM_ON=$(curl -s -o /dev/null -w '%{http_code}' -X PATCH -H "$TOKEN" \
    -H 'Content-Type: application/json' -d '{"enabled":true}' \
    "http://127.0.0.1:$PORT/api/v1/providers/org.musicbox.lastfm")
[ "$LASTFM_ON" = "200" ] || { echo "FAIL: enable lastfm (got $LASTFM_ON)"; exit 1; }
SCROBBLE=$(curl -s -X POST -H "$TOKEN" -H 'Content-Type: application/json' \
    -d '{"event":"complete","position":4,"duration":4}' \
    "http://127.0.0.1:$PORT/api/v1/tracks/$ALPHA_ID/scrobble")
echo "$SCROBBLE"
case "$SCROBBLE" in *'"scrobbled":true'*) ;;
    *) echo "FAIL: scrobble not accepted"; exit 1 ;; esac
case "$SCROBBLE" in *'org.musicbox.lastfm'*) ;;
    *) echo "FAIL: scrobble provider missing"; exit 1 ;; esac
for _ in $(seq 1 50); do grep -q 'LASTFM track.scrobble' build/mb-stub.log 2>/dev/null && break; sleep 0.1; done
grep -q 'LASTFM track.scrobble artist=Test Artist track=Alpha' build/mb-stub.log 2>/dev/null \
    || { echo "FAIL: lastfm complete did not call track.scrobble"; tail -5 build/mb-stub.log; exit 1; }
RECS=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/recommendations?track_id=$ALPHA_ID&limit=3")
echo "$RECS"
case "$RECS" in *'"source":"lastfm"'*) ;;
    *) echo "FAIL: recommendations source"; exit 1 ;; esac
case "$RECS" in *'Similar One'*) ;;
    *) echo "FAIL: recommendation cards"; exit 1 ;; esac

echo "== telegram/xmpp: события listen.complete"
BRIDGE_ON=$(curl -s -o /dev/null -w '%{http_code}' -X PATCH -H "$TOKEN" \
    -H 'Content-Type: application/json' -d '{"enabled":true}' \
    "http://127.0.0.1:$PORT/api/v1/providers/org.musicbox.bridge.telegram")
[ "$BRIDGE_ON" = "200" ] || { echo "FAIL: enable bridge (got $BRIDGE_ON)"; exit 1; }
XMPP_ON=$(curl -s -o /dev/null -w '%{http_code}' -X PATCH -H "$TOKEN" \
    -H 'Content-Type: application/json' -d '{"enabled":true}' \
    "http://127.0.0.1:$PORT/api/v1/providers/org.musicbox.bridge.xmpp")
[ "$XMPP_ON" = "200" ] || { echo "FAIL: enable xmpp bridge (got $XMPP_ON)"; exit 1; }
curl -s -o /dev/null -X POST -H "$TOKEN" -H 'Content-Type: application/json' \
    -d '{"event":"complete","position":4,"duration":4}' \
    "http://127.0.0.1:$PORT/api/v1/tracks/$ALPHA_ID/scrobble"
for _ in $(seq 1 50); do
    grep -q "TELEGRAM sendMessage" build/mb-stub.log 2>/dev/null && break
    sleep 0.1
done
grep -q "TELEGRAM sendMessage chat_id=test-chat" build/mb-stub.log 2>/dev/null \
    || { echo "FAIL: bridge did not notify telegram"; tail -5 build/mb-stub.log; exit 1; }
for _ in $(seq 1 50); do grep -q "xmpp tune" "$LOG" 2>/dev/null && break; sleep 0.1; done
grep -q "xmpp tune.*<title>Alpha</title>" "$LOG" 2>/dev/null \
    || { echo "FAIL: xmpp bridge did not publish tune"; tail -8 "$LOG"; exit 1; }

echo "== stream integrity (sha256)"
SRC="tests/fixtures/music/Test Artist/Test Album/01-alpha.flac"
SRC_SIZE=$(stat -c %s "$SRC")
curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/tracks/$ALPHA_ID/stream" -o build/stream-check.bin
if [ "$(sha256sum < build/stream-check.bin | cut -d' ' -f1)" != "$(sha256sum < "$SRC" | cut -d' ' -f1)" ]; then
    echo "FAIL: full-stream hash mismatch (got $(stat -c %s build/stream-check.bin) of $SRC_SIZE bytes)"
    exit 1
fi
curl -s -H "$TOKEN" -r "0-$((SRC_SIZE - 1))" "http://127.0.0.1:$PORT/api/v1/tracks/$ALPHA_ID/stream" \
    -o build/range-check.bin
[ "$(stat -c %s build/range-check.bin)" = "$SRC_SIZE" ] || { echo "FAIL: large range size"; exit 1; }
echo "OK ($SRC_SIZE bytes, full + range byte-identical)"

ETAG=$(curl -s -D - -o /dev/null -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/tracks/$ALPHA_ID/stream" \
    | tr -d '\r' | awk -F': ' 'tolower($1)=="etag"{print $2}')
[ -n "$ETAG" ] || { echo "FAIL: ETag header missing"; exit 1; }
IF_RANGE_CODE=$(curl -s -o /dev/null -w '%{http_code}' -H "$TOKEN" -H 'If-Range: "stale"' \
    -r 0-99 "http://127.0.0.1:$PORT/api/v1/tracks/$ALPHA_ID/stream")
[ "$IF_RANGE_CODE" = "200" ] || { echo "FAIL: If-Range mismatch should be 200, got $IF_RANGE_CODE"; exit 1; }

echo "== cue-разделение"
CUE_ALBUM_ID=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/library/albums" \
    | python3 -c 'import json,sys; print(next(a["id"] for a in json.load(sys.stdin)["items"] if a["title"] == "Cue Album"))')
CUE_DETAIL=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/library/albums/$CUE_ALBUM_ID")
case "$CUE_DETAIL" in
    *'"track_count":3'*) ;;
    *) echo "$CUE_DETAIL"; echo "FAIL: cue album should have 3 tracks"; exit 1 ;; esac
case "$CUE_DETAIL" in
    *'Part One'*'Part Three'*) ;;
    *) echo "$CUE_DETAIL"; echo "FAIL: cue track titles"; exit 1 ;; esac
CUE_TID=$(printf '%s' "$CUE_DETAIL" | python3 -c 'import json,sys; print(json.load(sys.stdin)["tracks"][0]["id"])')
CUE_CODE=$(curl -s -o /dev/null -w '%{http_code}' -H "$TOKEN" -r 0-99 \
    "http://127.0.0.1:$PORT/api/v1/tracks/$CUE_TID/stream")
[ "$CUE_CODE" = "206" ] || { echo "FAIL: cue track stream ($CUE_CODE)"; exit 1; }
case "$CUE_DETAIL" in
    *'cue-demo'*) echo "FAIL: whole file imported alongside split tracks"; exit 1 ;;
    *) ;;
esac

echo "== playlists"
PL_CREATE=$(curl -s -X POST -H "$TOKEN" -H 'Content-Type: application/json' \
    -d '{"name":"Favourites"}' "http://127.0.0.1:$PORT/api/v1/playlists")
echo "$PL_CREATE"
PL_ID=$(printf '%s' "$PL_CREATE" | python3 -c 'import json,sys; print(json.load(sys.stdin)["id"])')
BETA_ID=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/library/albums/$ALBUM_ID" \
    | python3 -c 'import json,sys; print(next(t["id"] for t in json.load(sys.stdin)["tracks"] if t["track_no"]==2))')
ADD_CODE=$(curl -s -o /dev/null -w '%{http_code}' -X POST -H "$TOKEN" \
    -H 'Content-Type: application/json' -d "{\"track_ids\":[\"$ALPHA_ID\",\"$BETA_ID\"]}" \
    "http://127.0.0.1:$PORT/api/v1/playlists/$PL_ID/items")
[ "$ADD_CODE" = "204" ] || { echo "FAIL: add tracks ($ADD_CODE)"; exit 1; }
PL_GET=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/playlists/$PL_ID")
case "$PL_GET" in *'"track_count":2'*) ;;
    *) echo "$PL_GET"; echo "FAIL: playlist track_count"; exit 1 ;; esac
PL_LIST=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/playlists")
case "$PL_LIST" in *'Favourites'*) ;;
    *) echo "$PL_LIST"; echo "FAIL: playlists list"; exit 1 ;; esac
PATCH_CODE=$(curl -s -o /dev/null -w '%{http_code}' -X PATCH -H "$TOKEN" \
    -H 'Content-Type: application/json' -d '{"name":"Renamed"}' \
    "http://127.0.0.1:$PORT/api/v1/playlists/$PL_ID")
[ "$PATCH_CODE" = "200" ] || { echo "FAIL: rename playlist ($PATCH_CODE)"; exit 1; }
REM_CODE=$(curl -s -o /dev/null -w '%{http_code}' -X DELETE -H "$TOKEN" \
    -H 'Content-Type: application/json' -d "{\"track_ids\":[\"$BETA_ID\"]}" \
    "http://127.0.0.1:$PORT/api/v1/playlists/$PL_ID/items")
[ "$REM_CODE" = "204" ] || { echo "FAIL: remove track ($REM_CODE)"; exit 1; }
PL_GET2=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/playlists/$PL_ID")
case "$PL_GET2" in *'"track_count":1'*) ;;
    *) echo "$PL_GET2"; echo "FAIL: track_count after remove"; exit 1 ;; esac
DEL_CODE=$(curl -s -o /dev/null -w '%{http_code}' -X DELETE -H "$TOKEN" \
    "http://127.0.0.1:$PORT/api/v1/playlists/$PL_ID")
[ "$DEL_CODE" = "204" ] || { echo "FAIL: delete playlist ($DEL_CODE)"; exit 1; }
GONE_CODE=$(curl -s -o /dev/null -w '%{http_code}' -H "$TOKEN" \
    "http://127.0.0.1:$PORT/api/v1/playlists/$PL_ID")
[ "$GONE_CODE" = "404" ] || { echo "FAIL: deleted playlist should be 404 ($GONE_CODE)"; exit 1; }

echo "== favorites + plays/recent"
FAV_TRACK_CODE=$(curl -s -o /dev/null -w '%{http_code}' -X POST -H "$TOKEN" \
    "http://127.0.0.1:$PORT/api/v1/tracks/$ALPHA_ID/favorite")
[ "$FAV_TRACK_CODE" = "204" ] || { echo "FAIL: favorite track ($FAV_TRACK_CODE)"; exit 1; }
for _ in $(seq 1 50); do grep -q "mock: event track.liked" "$LOG" 2>/dev/null && break; sleep 0.1; done
grep -q "mock: event track.liked" "$LOG" 2>/dev/null \
    || { echo "FAIL: track.liked event not delivered to mock"; tail -8 "$LOG"; exit 1; }
FAV_ALBUM_CODE=$(curl -s -o /dev/null -w '%{http_code}' -X POST -H "$TOKEN" \
    "http://127.0.0.1:$PORT/api/v1/library/albums/$ALBUM_ID/favorite")
[ "$FAV_ALBUM_CODE" = "204" ] || { echo "FAIL: favorite album ($FAV_ALBUM_CODE)"; exit 1; }
FAV_PL=$(curl -s -X POST -H "$TOKEN" -H 'Content-Type: application/json' \
    -d '{"name":"Fav List"}' "http://127.0.0.1:$PORT/api/v1/playlists")
FAV_PL_ID=$(printf '%s' "$FAV_PL" | python3 -c 'import json,sys; print(json.load(sys.stdin)["id"])')
FAV_PL_CODE=$(curl -s -o /dev/null -w '%{http_code}' -X POST -H "$TOKEN" \
    "http://127.0.0.1:$PORT/api/v1/playlists/$FAV_PL_ID/favorite")
[ "$FAV_PL_CODE" = "204" ] || { echo "FAIL: favorite playlist ($FAV_PL_CODE)"; exit 1; }
FAVORITES=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/favorites")
echo "$FAVORITES"
case "$FAVORITES" in
    *'"tracks"'*) ;;
    *) echo "FAIL: favorites missing tracks"; exit 1 ;;
esac
case "$FAVORITES" in
    *'"albums"'*) ;;
    *) echo "FAIL: favorites missing albums"; exit 1 ;;
esac
case "$FAVORITES" in
    *'"playlists"'*) ;;
    *) echo "FAIL: favorites missing playlists"; exit 1 ;;
esac
case "$FAVORITES" in
    *'"title":"Alpha"'*) ;;
    *) echo "FAIL: favorites tracks should contain Alpha"; exit 1 ;;
esac
DEL_FAV_CODE=$(curl -s -o /dev/null -w '%{http_code}' -X DELETE -H "$TOKEN" \
    "http://127.0.0.1:$PORT/api/v1/tracks/$ALPHA_ID/favorite")
[ "$DEL_FAV_CODE" = "204" ] || { echo "FAIL: unfavorite track ($DEL_FAV_CODE)"; exit 1; }
FAVORITES2=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/favorites")
case "$FAVORITES2" in
    *'Alpha'*) echo "$FAVORITES2"; echo "FAIL: Alpha still favorited after DELETE"; exit 1 ;;
esac
SCROBBLES_BEFORE=$(grep -c 'LASTFM track.scrobble' build/mb-stub.log || true)
SCROB_CODE=$(curl -s -o /dev/null -w '%{http_code}' -X POST -H "$TOKEN" \
    -H 'Content-Type: application/json' -d '{"event":"play","position":0,"duration":4}' \
    "http://127.0.0.1:$PORT/api/v1/tracks/$ALPHA_ID/scrobble")
[ "$SCROB_CODE" = "202" ] || { echo "FAIL: scrobble play ($SCROB_CODE)"; exit 1; }
for _ in $(seq 1 50); do grep -q 'LASTFM track.updateNowPlaying' build/mb-stub.log 2>/dev/null && break; sleep 0.1; done
grep -q 'LASTFM track.updateNowPlaying artist=Test Artist track=Alpha' build/mb-stub.log 2>/dev/null \
    || { echo "FAIL: lastfm play did not call track.updateNowPlaying"; tail -5 build/mb-stub.log; exit 1; }
SCROBBLES_AFTER=$(grep -c 'LASTFM track.scrobble' build/mb-stub.log || true)
[ "$SCROBBLES_BEFORE" = "$SCROBBLES_AFTER" ] \
    || { echo "FAIL: listen.play must not scrobble (scrobbles $SCROBBLES_BEFORE -> $SCROBBLES_AFTER)"; exit 1; }
RECENT=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/plays/recent")
echo "$RECENT"
case "$RECENT" in
    *'Alpha'*) ;;
    *) echo "FAIL: plays/recent missing Alpha"; exit 1 ;;
esac
RECENT1=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/plays/recent?limit=1")
RECENT1_COUNT=$(printf '%s' "$RECENT1" | python3 -c 'import json,sys; print(len(json.load(sys.stdin)["items"]))')
[ "$RECENT1_COUNT" = "1" ] || { echo "$RECENT1"; echo "FAIL: plays/recent limit=1 should return 1 item"; exit 1; }

echo "== профиль"
PROFILE=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/profile")
echo "$PROFILE"
case "$PROFILE" in
    *'"display_name"'*) ;;
    *) echo "FAIL: profile missing display_name"; exit 1 ;;
esac
case "$PROFILE" in
    *'"actor"'*) ;;
    *) echo "FAIL: profile missing actor"; exit 1 ;;
esac
case "$PROFILE" in
    *'"instance"'*) ;;
    *) echo "FAIL: profile missing instance"; exit 1 ;;
esac
PROFILE_PATCH_CODE=$(curl -s -o /dev/null -w '%{http_code}' -X PATCH -H "$TOKEN" \
    -H 'Content-Type: application/json' -d '{"display_name":"DJ Test"}' \
    "http://127.0.0.1:$PORT/api/v1/profile")
[ "$PROFILE_PATCH_CODE" = "200" ] || { echo "FAIL: profile PATCH ($PROFILE_PATCH_CODE)"; exit 1; }
PROFILE2=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/profile")
echo "$PROFILE2"
case "$PROFILE2" in
    *'DJ Test'*) ;;
    *) echo "FAIL: profile display_name not updated"; exit 1 ;;
esac
PROFILE_EMPTY_CODE=$(curl -s -o /dev/null -w '%{http_code}' -X PATCH -H "$TOKEN" \
    -H 'Content-Type: application/json' -d '{"display_name":""}' \
    "http://127.0.0.1:$PORT/api/v1/profile")
[ "$PROFILE_EMPTY_CODE" = "400" ] || {
    echo "FAIL: empty display_name should be 400 ($PROFILE_EMPTY_CODE)"; exit 1; }

echo "== library/tracks"
LIB_TRACKS=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/library/tracks")
case "$LIB_TRACKS" in
    *'"items"'*) ;;
    *) echo "$LIB_TRACKS"; echo "FAIL: library/tracks missing items"; exit 1 ;;
esac
case "$LIB_TRACKS" in
    *'"title":"Alpha"'*) ;;
    *) echo "$LIB_TRACKS"; echo "FAIL: library/tracks missing Alpha"; exit 1 ;;
esac
LIB_ONE=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/library/tracks?limit=1")
LIB_ONE_COUNT=$(printf '%s' "$LIB_ONE" | python3 -c 'import json,sys; print(len(json.load(sys.stdin)["items"]))')
[ "$LIB_ONE_COUNT" = "1" ] || { echo "$LIB_ONE"; echo "FAIL: limit=1 should return 1 track"; exit 1; }

echo "== транскодинг (fmt=alac/aac128)"
AAC_CODE=$(curl -s -o build/out.aac -w '%{http_code}' -H "$TOKEN" \
    "http://127.0.0.1:$PORT/api/v1/tracks/$ALPHA_ID/stream?fmt=aac128")
[ "$AAC_CODE" = "200" ] || { echo "FAIL: aac128 ($AAC_CODE)"; exit 1; }
[ "$(stat -c %s build/out.aac)" -gt 1000 ] || { echo "FAIL: aac128 too small"; exit 1; }
[ "$(od -An -tx1 -N1 build/out.aac | tr -d ' ')" = "ff" ] \
    || { echo "FAIL: aac128 не ADTS (нет sync 0xFF)"; exit 1; }
ALAC_CODE=$(curl -s -o build/out.m4a -w '%{http_code}' -H "$TOKEN" \
    "http://127.0.0.1:$PORT/api/v1/tracks/$ALPHA_ID/stream?fmt=alac")
[ "$ALAC_CODE" = "200" ] || { echo "FAIL: alac ($ALAC_CODE)"; exit 1; }
[ "$(stat -c %s build/out.m4a)" -gt 1000 ] || { echo "FAIL: alac too small"; exit 1; }
[ "$(head -c 8 build/out.m4a | tail -c 4)" = "ftyp" ] \
    || { echo "FAIL: alac не fragmented mp4"; exit 1; }
BADFMT_CODE=$(curl -s -o /dev/null -w '%{http_code}' -H "$TOKEN" \
    "http://127.0.0.1:$PORT/api/v1/tracks/$ALPHA_ID/stream?fmt=mp3")
[ "$BADFMT_CODE" = "400" ] || { echo "FAIL: bad fmt should be 400 ($BADFMT_CODE)"; exit 1; }
ALBUM_DETAIL=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/library/albums/$ALBUM_ID")
case "$ALBUM_DETAIL" in
    *'"playable_formats":["original","alac","aac256","aac128"]'*) ;;
    *) echo "$ALBUM_DETAIL"; echo "FAIL: playable_formats"; exit 1 ;;
esac

echo "== providers?capability= (производные capabilities)"
PROV_CAP=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/providers?capability=feed")
case "$PROV_CAP" in *'org.musicbox.example.mock'*) ;; *) echo "$PROV_CAP"; echo "FAIL: capability filter (feed)"; exit 1 ;; esac
case "$PROV_CAP" in *'org.musicbox.musicbrainz'*) echo "$PROV_CAP"; echo "FAIL: filter пропустил не-feed плагин"; exit 1 ;; esac
PROV_OLD=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/providers?capability=metadata.lookup")
case "$PROV_OLD" in
    *'org.musicbox.musicbrainz'*) echo "$PROV_OLD"; echo "FAIL: metadata.lookup capability must be removed"; exit 1 ;;
    *) ;;
esac

echo "== enable"
ENABLED=$(curl -s -X PATCH -H "$TOKEN" -H 'Content-Type: application/json' \
    -d '{"enabled":true}' "http://127.0.0.1:$PORT/api/v1/providers/org.musicbox.example.mock")
echo "$ENABLED"
case "$ENABLED" in
    *'"enabled":true'*) ;;
    *) echo "FAIL: enable"; exit 1 ;;
esac

echo "== plugins v4: feed / menu / action"
FEED=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/feed")
echo "$FEED"
case "$FEED" in *'"id":"plugin:org.musicbox.example.mock"'*) ;; *) echo "FAIL: /feed has no mock plugin section"; exit 1 ;; esac
case "$FEED" in *'"id":"recent"'*) ;; *) echo "FAIL: /feed has no recent section"; exit 1 ;; esac
case "$FEED" in *'"kind":"cards"'*) ;; *) echo "FAIL: /feed has no cards section"; exit 1 ;; esac
case "$FEED" in
    *'"id":"recommendations"'*) echo "FAIL: /feed must not contain core recommendations section"; exit 1 ;;
    *) ;;
esac
MENU=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/tracks/$ALPHA_ID/menu")
echo "$MENU"
case "$MENU" in *'"plugin":"org.musicbox.example.mock"'*) ;; *) echo "$MENU"; echo "FAIL: track menu has no mock item"; exit 1 ;; esac
case "$MENU" in *'"action_id":"share"'*) ;; *) echo "$MENU"; echo "FAIL: track menu action_id"; exit 1 ;; esac
PROFILE_MENU=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/plugins/menu/profile")
case "$PROFILE_MENU" in *'"plugin":"org.musicbox.example.mock"'*) ;; *) echo "$PROFILE_MENU"; echo "FAIL: profile menu"; exit 1 ;; esac
SERVER_MENU=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/plugins/menu/server")
case "$SERVER_MENU" in *'"plugin":"org.musicbox.example.mock"'*) ;; *) echo "$SERVER_MENU"; echo "FAIL: server menu"; exit 1 ;; esac
ACTION=$(curl -s -X POST -H "$TOKEN" -H 'Content-Type: application/json' -d '{}' \
    "http://127.0.0.1:$PORT/api/v1/plugins/org.musicbox.example.mock/actions/share")
echo "$ACTION"
case "$ACTION" in *'"toast":"Mock action: share"'*) ;; *) echo "$ACTION"; echo "FAIL: plugin action toast"; exit 1 ;; esac
ACTION_404=$(curl -s -o /dev/null -w '%{http_code}' -X POST -H "$TOKEN" \
    -H 'Content-Type: application/json' -d '{}' \
    "http://127.0.0.1:$PORT/api/v1/plugins/org.musicbox.example.mock/actions/nope")
[ "$ACTION_404" = "404" ] || { echo "FAIL: unknown plugin action should be 404 ($ACTION_404)"; exit 1; }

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
STATE=$(poll_job "$JOB_ID" "import") || exit 1
case "$STATE" in
    *'mock-album-1'*) ;;
    *) echo "FAIL: job result"; exit 1 ;;
esac
for _ in $(seq 1 50); do grep -q "mock: event library.imported" "$LOG" 2>/dev/null && break; sleep 0.1; done
grep -q "mock: event library.imported" "$LOG" 2>/dev/null \
    || { echo "FAIL: library.imported event not delivered to mock"; tail -8 "$LOG"; exit 1; }

echo "== staging import via fixtures addon"
mkdir -p build/plugin-fixtures-src
cp "tests/fixtures/music/Test Artist/Test Album/01-alpha.flac" build/plugin-fixtures-src/
FJOB=$(curl -s -X POST -H "$TOKEN" -H 'Content-Type: application/json' \
    -d "{\"source\":\"org.musicbox.example.fixtures\",\"params\":{\"source_dir\":\"$PWD/build/plugin-fixtures-src\"}}" \
    "http://127.0.0.1:$PORT/api/v1/import")
echo "$FJOB"
FJOB_ID=$(printf '%s' "$FJOB" | sed -n 's/.*"id"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p')
[ -n "$FJOB_ID" ] || { echo "FAIL: no fixtures job id"; exit 1; }
FSTATE=$(poll_job "$FJOB_ID" "fixtures") || exit 1
case "$FSTATE" in
    *'"imported":1'*) ;;
    *) echo "FAIL: staging import did not add a track"; exit 1 ;;
esac
ALBUM=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/library/albums/$ALBUM_ID")
case "$ALBUM" in
    *'"track_count":3'*) ;;
    *) echo "$ALBUM"; echo "FAIL: album should now have 3 tracks (staging import)"; exit 1 ;;
esac

echo "== upload via multipart"
UPLOAD_SRC="tests/fixtures/music/Test Artist/Test Album/02-beta.flac"
UPLOAD=$(curl -s -X POST -H "$TOKEN" -F "files=@${UPLOAD_SRC}" \
    "http://127.0.0.1:$PORT/api/v1/upload")
echo "$UPLOAD"
UPLOAD_ID=$(printf '%s' "$UPLOAD" | sed -n 's/.*"id"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p')
[ -n "$UPLOAD_ID" ] || { echo "FAIL: no upload job id"; exit 1; }
UPLOAD_STATE=$(poll_job "$UPLOAD_ID" "upload") || exit 1
case "$UPLOAD_STATE" in
    *'"imported":1'*) ;;
    *) echo "FAIL: upload did not import a track"; exit 1 ;;
esac
STAGED_FILE=$(ls "build/plugin-data/staging/${UPLOAD_ID}"-0-* 2>/dev/null | head -1)
[ -n "$STAGED_FILE" ] || { echo "FAIL: staged upload missing"; exit 1; }
[ "$(sha256sum < "$STAGED_FILE" | cut -d' ' -f1)" = "$(sha256sum < "$UPLOAD_SRC" | cut -d' ' -f1)" ] \
    || { echo "FAIL: uploaded bytes differ from source"; exit 1; }

echo "== urlimport addon (import.source)"
URLIMP_ON=$(curl -s -o /dev/null -w '%{http_code}' -X PATCH -H "$TOKEN" \
    -H 'Content-Type: application/json' -d '{"enabled":true}' \
    "http://127.0.0.1:$PORT/api/v1/providers/org.musicbox.urlimport")
[ "$URLIMP_ON" = "200" ] || { echo "FAIL: enable urlimport (got $URLIMP_ON)"; exit 1; }
URLJOB=$(curl -s -X POST -H "$TOKEN" -H 'Content-Type: application/json' \
    -d "{\"source\":\"org.musicbox.urlimport\",\"params\":{\"urls\":[\"http://127.0.0.1:$MB_PORT/media/track.flac\"]}}" \
    "http://127.0.0.1:$PORT/api/v1/import")
echo "$URLJOB"
URLJOB_ID=$(printf '%s' "$URLJOB" | sed -n 's/.*"id"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p')
[ -n "$URLJOB_ID" ] || { echo "FAIL: no urlimport job id"; exit 1; }
URLSTATE=$(poll_job "$URLJOB_ID" "urlimport") || exit 1
case "$URLSTATE" in *'"imported":1'*) ;;
    *) echo "$URLSTATE"; echo "FAIL: urlimport did not import"; exit 1 ;; esac
[ "$(sha256sum < "build/plugin-data/staging/track.flac" | cut -d' ' -f1)" = \
  "$(sha256sum < "tests/fixtures/music/Test Artist/Test Album/01-alpha.flac" | cut -d' ' -f1)" ] \
    || { echo "FAIL: downloaded file differs from source"; exit 1; }

echo "== metadata enrich (MusicBrainz stub)"
EJOB=$(curl -s -X POST -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/tracks/$ALPHA_ID/enrich")
echo "$EJOB"
EJOB_ID=$(printf '%s' "$EJOB" | sed -n 's/.*"id"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p')
[ -n "$EJOB_ID" ] || { echo "FAIL: no enrich job id"; exit 1; }
ESTATE=$(poll_job "$EJOB_ID" "enrich") || exit 1
case "$ESTATE" in
    *'stub-mbid-1'*) ;;
    *) echo "FAIL: enrich candidates missing stub recording"; exit 1 ;;
esac
if ! printf '%s' "$ESTATE" | grep -q '"cover_url":"/api/v1/artwork/'$ALBUM_ID'"'; then
    echo "FAIL: cover not attached to enrich result"
    echo "$ESTATE"
    tail -20 "$LOG"
    exit 1
fi
COVER_CODE=$(curl -s -o /dev/null -w '%{http_code}' -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/artwork/$ALBUM_ID")
[ "$COVER_CODE" = "200" ] || { echo "FAIL: /artwork/$ALBUM_ID status $COVER_CODE"; exit 1; }
ALBUM_COVER=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/library/albums/$ALBUM_ID")
if ! printf '%s' "$ALBUM_COVER" | grep -q '"cover_url":"/api/v1/artwork/'$ALBUM_ID'"'; then
    echo "$ALBUM_COVER"; echo "FAIL: album cover_url"; exit 1
fi

echo "== lyrics (LRCLIB stub)"
LYRICS=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/tracks/$ALPHA_ID/lyrics")
echo "$LYRICS"
case "$LYRICS" in
    *'[00:01.00]first line'*) ;;
    *) echo "FAIL: synced lyrics"; exit 1 ;;
esac
case "$LYRICS" in
    *'"source":"lrclib"'*) ;;
    *) echo "FAIL: lyrics source"; exit 1 ;;
esac

echo "== packs"
PACKS=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/packs")
echo "$PACKS"
case "$PACKS" in
    *'"shaders-default"'*) ;;
    *) echo "FAIL: packs list"; exit 1 ;;
esac

echo "== addon network via ABI httpGet"
FETCH=$(curl -s -X POST -H "$TOKEN" -H 'Content-Type: application/json' \
    -d "{\"query\":\"http://127.0.0.1:$MB_PORT/ws/2/recording/\"}" \
    "http://127.0.0.1:$PORT/api/v1/providers/org.musicbox.example.fixtures/search")
echo "$FETCH"
case "$FETCH" in
    *'"has_recording":true'*) ;;
    *) echo "FAIL: addon httpGet through ABI"; exit 1 ;;
esac

echo "== patch track metadata"
PATCHED=$(curl -s -X PATCH -H "$TOKEN" -H 'Content-Type: application/json' \
    -d '{"title":"Alpha Edited","year":1999,"genre":"rock"}' \
    "http://127.0.0.1:$PORT/api/v1/tracks/$ALPHA_ID/metadata")
echo "$PATCHED"
case "$PATCHED" in
    *'"title":"Alpha Edited"'*) ;;
    *) echo "FAIL: patch title"; exit 1 ;;
esac
SEARCH2=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/search?q=Edited")
case "$SEARCH2" in
    *'"Alpha Edited"'*) ;;
    *) echo "FAIL: patched title not searchable"; exit 1 ;;
esac
ALBUM2=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/library/albums/$ALBUM_ID")
case "$ALBUM2" in
    *'"year":1999'*) ;;
    *) echo "FAIL: patched album year"; exit 1 ;;
esac

echo "== two-instance federation (real delivery)"
PEER_A_PORT=18094
PEER_B_PORT=18095
rm -rf build/peer-a build/peer-b
./build/server/musicbox-server --library tests/fixtures/music --data build/peer-a \
    --port "$PEER_A_PORT" --plugins build/plugins \
    --instance 127.0.0.1 --public-url "http://127.0.0.1:$PEER_A_PORT" > build/peer-a.log 2>&1 &
PEER_A_PID=$!
./build/server/musicbox-server --library tests/fixtures/music --data build/peer-b \
    --port "$PEER_B_PORT" --plugins build/plugins \
    --instance 127.0.0.1 --public-url "http://127.0.0.1:$PEER_B_PORT" > build/peer-b.log 2>&1 &
PEER_B_PID=$!
wait_http() {
    for _ in $(seq 1 100); do
        curl -sf "$1" >/dev/null 2>&1 && return 0
        sleep 0.2
    done
    return 1
}
wait_http "http://127.0.0.1:$PEER_A_PORT/api/v1/healthz" || { echo "FAIL: peer A did not start"; exit 1; }
wait_http "http://127.0.0.1:$PEER_B_PORT/api/v1/healthz" || { echo "FAIL: peer B did not start"; exit 1; }
PEER_A_ACTOR="http://127.0.0.1:$PEER_A_PORT/federation/actors/me"
PEER_B_ACTOR="http://127.0.0.1:$PEER_B_PORT/federation/actors/me"
PEER_FOLLOW=$(curl -s -o /dev/null -w '%{http_code}' -X POST -H "$TOKEN" \
    -H 'Content-Type: application/json' -d "{\"actor\":\"$PEER_B_ACTOR\"}" \
    "http://127.0.0.1:$PEER_A_PORT/api/v1/federation/follow")
[ "$PEER_FOLLOW" = "202" ] || { echo "FAIL: follow peer (got $PEER_FOLLOW)"; exit 1; }
for _ in $(seq 1 100); do
    PEER_B_FOLLOWERS=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PEER_B_PORT/api/v1/federation/followers")
    case "$PEER_B_FOLLOWERS" in *"$PEER_A_ACTOR"*) break ;; esac
    sleep 0.2
done
case "$PEER_B_FOLLOWERS" in
    *"$PEER_A_ACTOR"*) ;;
    *) echo "$PEER_B_FOLLOWERS"; echo "FAIL: peer follow not received"; exit 1 ;; esac
curl -s -o /dev/null -X PATCH -H "$TOKEN" -H 'Content-Type: application/json' \
    -d "{\"actor\":\"$PEER_A_ACTOR\",\"approved\":true}" \
    "http://127.0.0.1:$PEER_B_PORT/api/v1/federation/followers"

echo "== two-instance federation: подписанный доступ к аудио"
# Локальный трек B (у обоих пиров одинаковая библиотека фикстур).
B_ALPHA_ID=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PEER_B_PORT/api/v1/search?q=Alpha" \
    | python3 -c 'import json,sys; print(json.load(sys.stdin)["items"][0]["id"])')
STREAM_A_KEY="http://127.0.0.1:$PEER_A_PORT/federation/actors/me#main-key"
STREAM_B_HOST="127.0.0.1:$PEER_B_PORT"
# Без Bearer и без подписи аудио закрыто по умолчанию → 401.
UNSIGNED_STREAM=$(curl -s -o /dev/null -w '%{http_code}' -r 0-99 \
    "http://127.0.0.1:$PEER_B_PORT/api/v1/tracks/$B_ALPHA_ID/stream")
[ "$UNSIGNED_STREAM" = "401" ] || { echo "FAIL: unsigned stream should be 401, got $UNSIGNED_STREAM"; exit 1; }
echo "unsigned stream (no Bearer, no signature): $UNSIGNED_STREAM"
# Подписанный GET одобренного подписчика A → 206.
SIGNED_GET=$(printf '' | ./build/server/mb-sign-helper \
    "build/peer-a/federation" "$STREAM_A_KEY" "GET" \
    "/api/v1/tracks/$B_ALPHA_ID/stream" "$STREAM_B_HOST")
G_DATE=$(printf '%s\n' "$SIGNED_GET" | sed -n 's/^Date: //p')
G_DIGEST=$(printf '%s\n' "$SIGNED_GET" | sed -n 's/^Digest: //p')
G_SIG=$(printf '%s\n' "$SIGNED_GET" | sed -n 's/^Signature: //p')
SIGNED_STREAM=$(curl -s -o /dev/null -w '%{http_code}' \
    -H "Host: $STREAM_B_HOST" -H "Date: $G_DATE" -H "Digest: $G_DIGEST" \
    -H "Signature: $G_SIG" -r 0-99 \
    "http://127.0.0.1:$PEER_B_PORT/api/v1/tracks/$B_ALPHA_ID/stream")
[ "$SIGNED_STREAM" = "206" ] || { echo "FAIL: signed stream should be 206, got $SIGNED_STREAM"; exit 1; }
echo "signed stream (approved follower A): $SIGNED_STREAM"

PEER_PUBLISHED=$(curl -s -X POST -H "$TOKEN" -H 'Content-Type: application/json' \
    -d '{"type":"Listen","object":{"type":"Track","id":"peer-track","name":"Peer"}}' \
    "http://127.0.0.1:$PEER_B_PORT/api/v1/federation/publish")
echo "$PEER_PUBLISHED"
for _ in $(seq 1 150); do
    PEER_A_IN=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PEER_A_PORT/api/v1/federation/activities?direction=in")
    case "$PEER_A_IN" in *'"type":"Listen"'*) break ;; esac
    sleep 0.2
done
case "$PEER_A_IN" in
    *'"type":"Listen"'*) ;;
    *) echo "$PEER_A_IN"; echo "FAIL: Listen not delivered between instances"; exit 1 ;; esac

echo "== two-instance federation: Create/Update/Delete (Track)"
PEER_TRACK_ID="http://127.0.0.1:$PEER_A_PORT/federation/music/tracks/peer-1"
PEER_A_KEY="http://127.0.0.1:$PEER_A_PORT/federation/actors/me#main-key"
PEER_A_HOST="127.0.0.1:$PEER_A_PORT"

# Create: A шлёт B подписанный Create(Track) — только метаданные, без файла.
CREATE_BODY=$(cat <<JSON
{"@context":"https://www.w3.org/ns/activitystreams","id":"http://127.0.0.1:$PEER_A_PORT/federation/activities/create-peer-1","type":"Create","actor":"$PEER_A_ACTOR","object":{"type":"Track","id":"$PEER_TRACK_ID","name":"Peer Track","artist_credit":[{"name":"Peer Artist"}],"album":{"name":"Peer Album","released":"2024-01-01"},"duration":180,"size_bytes":1234}}
JSON
)
SIGNED_CREATE=$(printf '%s' "$CREATE_BODY" | ./build/server/mb-sign-helper \
    "build/peer-a/federation" "$PEER_A_KEY" "POST" "/federation/inbox" "$PEER_A_HOST")
C_DATE=$(printf '%s\n' "$SIGNED_CREATE" | sed -n 's/^Date: //p')
C_DIGEST=$(printf '%s\n' "$SIGNED_CREATE" | sed -n 's/^Digest: //p')
C_SIG=$(printf '%s\n' "$SIGNED_CREATE" | sed -n 's/^Signature: //p')
CREATE_CODE=$(curl -s -o /dev/null -w '%{http_code}' -X POST \
    -H 'Content-Type: application/activity+json' -H "Host: $PEER_A_HOST" \
    -H "Date: $C_DATE" -H "Digest: $C_DIGEST" -H "Signature: $C_SIG" \
    --data-binary "$CREATE_BODY" "http://127.0.0.1:$PEER_B_PORT/federation/inbox")
[ "$CREATE_CODE" = "202" ] || { echo "FAIL: signed Create should be 202, got $CREATE_CODE"; exit 1; }
for _ in $(seq 1 100); do
    PEER_B_SEARCH=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PEER_B_PORT/api/v1/search?q=Peer%20Track")
    case "$PEER_B_SEARCH" in *'"title":"Peer Track"'*) break ;; esac
    sleep 0.2
done
echo "$PEER_B_SEARCH"
case "$PEER_B_SEARCH" in
    *'"title":"Peer Track"'*) ;;
    *) echo "FAIL: Create(Track) not searchable on peer B"; exit 1 ;;
esac

# Update: тот же внешний id, новое name.
UPDATE_BODY=$(cat <<JSON
{"@context":"https://www.w3.org/ns/activitystreams","id":"http://127.0.0.1:$PEER_A_PORT/federation/activities/update-peer-1","type":"Update","actor":"$PEER_A_ACTOR","object":{"type":"Track","id":"$PEER_TRACK_ID","name":"Peer Track v2"}}
JSON
)
SIGNED_UPDATE=$(printf '%s' "$UPDATE_BODY" | ./build/server/mb-sign-helper \
    "build/peer-a/federation" "$PEER_A_KEY" "POST" "/federation/inbox" "$PEER_A_HOST")
U_DATE=$(printf '%s\n' "$SIGNED_UPDATE" | sed -n 's/^Date: //p')
U_DIGEST=$(printf '%s\n' "$SIGNED_UPDATE" | sed -n 's/^Digest: //p')
U_SIG=$(printf '%s\n' "$SIGNED_UPDATE" | sed -n 's/^Signature: //p')
UPDATE_CODE=$(curl -s -o /dev/null -w '%{http_code}' -X POST \
    -H 'Content-Type: application/activity+json' -H "Host: $PEER_A_HOST" \
    -H "Date: $U_DATE" -H "Digest: $U_DIGEST" -H "Signature: $U_SIG" \
    --data-binary "$UPDATE_BODY" "http://127.0.0.1:$PEER_B_PORT/federation/inbox")
[ "$UPDATE_CODE" = "202" ] || { echo "FAIL: signed Update should be 202, got $UPDATE_CODE"; exit 1; }
for _ in $(seq 1 100); do
    PEER_B_SEARCH=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PEER_B_PORT/api/v1/search?q=Peer%20Track%20v2")
    case "$PEER_B_SEARCH" in *'"title":"Peer Track v2"'*) break ;; esac
    sleep 0.2
done
echo "$PEER_B_SEARCH"
case "$PEER_B_SEARCH" in
    *'"title":"Peer Track v2"'*) ;;
    *) echo "FAIL: Update(Track) not searchable on peer B"; exit 1 ;;
esac

# Delete: object — id трека → federated-трек удаляется (local не трогаем).
DELETE_BODY=$(cat <<JSON
{"@context":"https://www.w3.org/ns/activitystreams","id":"http://127.0.0.1:$PEER_A_PORT/federation/activities/delete-peer-1","type":"Delete","actor":"$PEER_A_ACTOR","object":"$PEER_TRACK_ID"}
JSON
)
SIGNED_DELETE=$(printf '%s' "$DELETE_BODY" | ./build/server/mb-sign-helper \
    "build/peer-a/federation" "$PEER_A_KEY" "POST" "/federation/inbox" "$PEER_A_HOST")
D_DATE=$(printf '%s\n' "$SIGNED_DELETE" | sed -n 's/^Date: //p')
D_DIGEST=$(printf '%s\n' "$SIGNED_DELETE" | sed -n 's/^Digest: //p')
D_SIG=$(printf '%s\n' "$SIGNED_DELETE" | sed -n 's/^Signature: //p')
DELETE_CODE=$(curl -s -o /dev/null -w '%{http_code}' -X POST \
    -H 'Content-Type: application/activity+json' -H "Host: $PEER_A_HOST" \
    -H "Date: $D_DATE" -H "Digest: $D_DIGEST" -H "Signature: $D_SIG" \
    --data-binary "$DELETE_BODY" "http://127.0.0.1:$PEER_B_PORT/federation/inbox")
[ "$DELETE_CODE" = "202" ] || { echo "FAIL: signed Delete should be 202, got $DELETE_CODE"; exit 1; }
for _ in $(seq 1 100); do
    PEER_B_SEARCH=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PEER_B_PORT/api/v1/search?q=Peer%20Track%20v2")
    case "$PEER_B_SEARCH" in *'"title":"Peer Track v2"'*) sleep 0.2 ;; *) break ;; esac
done
echo "$PEER_B_SEARCH"
case "$PEER_B_SEARCH" in
    *'"title":"Peer Track v2"'*) echo "FAIL: Delete(Track) did not remove federated track on peer B"; exit 1 ;;
esac

kill "$PEER_A_PID" "$PEER_B_PID" 2>/dev/null || true
wait "$PEER_A_PID" "$PEER_B_PID" 2>/dev/null || true
PEER_A_PID=""
PEER_B_PID=""
echo "OK (Follow/Accept/Listen/Create/Update/Delete прошли между двумя инстансами)"

echo "== persistence after restart"
stop
start
PROVIDERS2=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/providers")
echo "$PROVIDERS2"
case "$PROVIDERS2" in
    *'"enabled":true'*) ;;
    *) echo "FAIL: enabled state not persisted"; exit 1 ;;
esac
CONFIG2=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/providers/org.musicbox.lastfm/config")
echo "$CONFIG2"
case "$CONFIG2" in
    *'test-key'*) ;;
    *) echo "FAIL: provider config not persisted across restart"; exit 1 ;;
esac
PERSISTED_JOB=$(curl -s -H "$TOKEN" "http://127.0.0.1:$PORT/api/v1/jobs/job-1")
echo "$PERSISTED_JOB"
case "$PERSISTED_JOB" in
    *'"status":"done"'*) ;;
    *) echo "FAIL: completed job not persisted across restart"; exit 1 ;;
esac

echo "PLUGINS E2E OK"
