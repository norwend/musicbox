#!/usr/bin/env bash
# E2E API-1/API-5 (ui-spec §18): детали плейлиста (items) и добавление/удаление
# треков. Сценарий: создать плейлист → добавить 2 трека → GET /playlists/{id}:
# items == 2, поля сохранены; POST items [3-й] → track_count растёт до 3;
# DELETE items [3-й] (тело track_ids, как у POST) → track_count падает до 2;
# 404 на чужой id.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"

PORT="${PORT:-18081}"
DATA="build/e2e-playlists-data"
LOG="build/e2e-playlists.log"
TOKEN='Authorization: Bearer musicbox-dev'
BASE="http://127.0.0.1:$PORT"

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

rm -rf "$DATA"
./build/server/musicbox-server --library tests/fixtures/music --data "$DATA" \
    --no-watch --port "$PORT" > "$LOG" 2>&1 &
SERVER_PID=$!
for _ in $(seq 1 100); do
    curl -sf "$BASE/api/v1/healthz" >/dev/null && break
    sleep 0.2
done
curl -sf "$BASE/api/v1/healthz" >/dev/null || { echo "FAIL: server did not start"; cat "$LOG"; exit 1; }

echo "== API-1: create playlist, add 2 tracks"
TRACK_IDS=$(curl -fsS -H "$TOKEN" "$BASE/api/v1/library/tracks" | python3 -c '
import json, sys
items = json.load(sys.stdin)["items"]
if len(items) < 3:
    raise SystemExit("need >= 3 fixture tracks")
print(items[0]["id"], items[1]["id"], items[2]["id"])')
read -r TRACK1 TRACK2 TRACK3 <<< "$TRACK_IDS"

CREATE=$(curl -fsS -X POST -H "$TOKEN" -H 'Content-Type: application/json' \
    -d '{"name":"E2E API-1","description":"e2e detail","visibility":"private"}' \
    "$BASE/api/v1/playlists")
PLAYLIST_ID=$(printf '%s' "$CREATE" | python3 -c 'import json,sys; print(json.load(sys.stdin)["id"])')
curl -fsS -X POST -H "$TOKEN" -H 'Content-Type: application/json' \
    -d "{\"track_ids\":[\"$TRACK1\",\"$TRACK2\"]}" \
    "$BASE/api/v1/playlists/$PLAYLIST_ID/items"

echo "== API-1: GET detail — items == 2, поля сохранены"
DETAIL=$(curl -fsS -H "$TOKEN" "$BASE/api/v1/playlists/$PLAYLIST_ID")
printf '%s' "$DETAIL" | TRACK1="$TRACK1" TRACK2="$TRACK2" python3 -c '
import json, os, sys
d = json.load(sys.stdin)
assert d["name"] == "E2E API-1", d.get("name")
assert d["description"] == "e2e detail", d.get("description")
assert d["visibility"] == "private", d.get("visibility")
assert d["track_count"] == 2, d.get("track_count")
items = d.get("items")
assert isinstance(items, list), items
assert len(items) == 2, items
got = {str(t["id"]) for t in items}
want = {os.environ["TRACK1"], os.environ["TRACK2"]}
assert got == want, (got, want)
assert all("title" in t and "duration" in t for t in items), items
print("detail items:", sorted(got))'

STATUS=$(curl -s -o /dev/null -w '%{http_code}' -H "$TOKEN" "$BASE/api/v1/playlists/999999")
[ "$STATUS" = "404" ] || { echo "FAIL: missing playlist status $STATUS"; exit 1; }

echo "== API-5: add 3rd track → track_count растёт"
curl -fsS -X POST -H "$TOKEN" -H 'Content-Type: application/json' \
    -d "{\"track_ids\":[\"$TRACK3\"]}" \
    "$BASE/api/v1/playlists/$PLAYLIST_ID/items"
DETAIL_ADD=$(curl -fsS -H "$TOKEN" "$BASE/api/v1/playlists/$PLAYLIST_ID")
printf '%s' "$DETAIL_ADD" | TRACK3="$TRACK3" python3 -c '
import json, os, sys
d = json.load(sys.stdin)
assert d["track_count"] == 3, d.get("track_count")
items = d.get("items")
assert isinstance(items, list) and len(items) == 3, items
assert os.environ["TRACK3"] in {str(t["id"]) for t in items}, items
print("after add track_count:", d["track_count"])'

echo "== API-5: remove 3rd track → track_count падает"
curl -fsS -X DELETE -H "$TOKEN" -H 'Content-Type: application/json' \
    -d "{\"track_ids\":[\"$TRACK3\"]}" \
    "$BASE/api/v1/playlists/$PLAYLIST_ID/items"
DETAIL_REMOVE=$(curl -fsS -H "$TOKEN" "$BASE/api/v1/playlists/$PLAYLIST_ID")
printf '%s' "$DETAIL_REMOVE" | TRACK1="$TRACK1" TRACK2="$TRACK2" TRACK3="$TRACK3" python3 -c '
import json, os, sys
d = json.load(sys.stdin)
assert d["track_count"] == 2, d.get("track_count")
items = d.get("items")
assert isinstance(items, list) and len(items) == 2, items
got = {str(t["id"]) for t in items}
assert got == {os.environ["TRACK1"], os.environ["TRACK2"]}, got
assert os.environ["TRACK3"] not in got, got
print("after remove track_count:", d["track_count"])'

echo "OK: API-1 playlist detail items == 2; API-5 add/remove track_count 2→3→2"
