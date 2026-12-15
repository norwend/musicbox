#!/usr/bin/env bash
# E2E AUTH-9: авторизация владельца — логин/логаут/смена пароля, Bearer-гейт,
# bootstrap-токен; пароли не должны попадать в логи сервера (AUTH-H).
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"

PORT="${PORT:-18082}"
DATA="build/e2e-auth-data"
LOG="build/e2e-auth.log"
DATA_NOPASS="build/e2e-auth-nopass-data"
LOG_NOPASS="build/e2e-auth-nopass.log"
BASE="http://127.0.0.1:$PORT"
BOOTSTRAP="musicbox-dev"
PASSWORD="secret123"
NEW_PASSWORD="newsecret456"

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

expect_code() {
    local label="$1" expected="$2" actual="$3"
    if [ "$expected" != "$actual" ]; then
        echo "FAIL: $label: expected HTTP $expected, got $actual"
        exit 1
    fi
}

expect_error() {
    local label="$1" body="$2" code="$3"
    case "$body" in
        *"\"error\":\"$code\""*) ;;
        *) echo "FAIL: $label: expected error '$code' in: $body"; exit 1 ;;
    esac
}

json_field() {
    python3 -c 'import json,sys; print(json.load(sys.stdin)[sys.argv[1]])' "$1"
}

rm -rf "$DATA" "$DATA_NOPASS"

echo "== AUTH-followup: сервер без --password — пользователь/пароль не настроены"
./build/server/musicbox-server --library tests/fixtures/music --data "$DATA_NOPASS" \
    --port "$PORT" --no-watch --username owner > "$LOG_NOPASS" 2>&1 &
SERVER_PID=$!
for _ in $(seq 1 100); do
    curl -sf "$BASE/api/v1/healthz" >/dev/null && break
    sleep 0.2
done
curl -sf "$BASE/api/v1/healthz" >/dev/null || { echo "FAIL: nopass server did not start"; cat "$LOG_NOPASS"; exit 1; }

echo "== AUTH-followup: change-password без настроенного пользователя → 503"
CODE=$(curl -s -o build/e2e-auth-nopass-change.json -w '%{http_code}' -X POST \
    -H "Authorization: Bearer $BOOTSTRAP" -H 'Content-Type: application/json' \
    -d "{\"old_password\":\"$PASSWORD\",\"new_password\":\"$NEW_PASSWORD\"}" \
    "$BASE/api/v1/auth/change-password")
expect_code "change-password without configured user" 503 "$CODE"
expect_error "change-password without configured user body" \
    "$(cat build/e2e-auth-nopass-change.json)" auth_not_configured
stop

./build/server/musicbox-server --library tests/fixtures/music --data "$DATA" \
    --port "$PORT" --no-watch --username owner --password "$PASSWORD" > "$LOG" 2>&1 &
SERVER_PID=$!
for _ in $(seq 1 100); do
    curl -sf "$BASE/api/v1/healthz" >/dev/null && break
    sleep 0.2
done
curl -sf "$BASE/api/v1/healthz" >/dev/null || { echo "FAIL: server did not start"; cat "$LOG"; exit 1; }

echo "== AUTH-C: bootstrap-токен работает"
CODE=$(curl -s -o build/e2e-auth-bootstrap.json -w '%{http_code}' \
    -H "Authorization: Bearer $BOOTSTRAP" "$BASE/api/v1/library/albums")
expect_code "bootstrap albums" 200 "$CODE"

echo "== AUTH-3: нет токена → 401 missing_token"
CODE=$(curl -s -o build/e2e-auth-missing.json -w '%{http_code}' "$BASE/api/v1/library/albums")
expect_code "missing token" 401 "$CODE"
expect_error "missing token body" "$(cat build/e2e-auth-missing.json)" missing_token

echo "== AUTH-A: неверные креды → 401 invalid_credentials"
CODE=$(curl -s -o build/e2e-auth-wrong.json -w '%{http_code}' -X POST \
    -H 'Content-Type: application/json' -d '{"username":"owner","password":"wrong"}' \
    "$BASE/api/v1/auth/login")
expect_code "login wrong password" 401 "$CODE"
expect_error "login wrong body" "$(cat build/e2e-auth-wrong.json)" invalid_credentials

echo "== AUTH-followup: пустой пароль → 400 invalid_request"
CODE=$(curl -s -o build/e2e-auth-empty-password.json -w '%{http_code}' -X POST \
    -H 'Content-Type: application/json' -d '{"username":"owner","password":""}' \
    "$BASE/api/v1/auth/login")
expect_code "login empty password" 400 "$CODE"
expect_error "login empty password body" \
    "$(cat build/e2e-auth-empty-password.json)" invalid_request

echo "== AUTH-A: login → токен"
LOGIN=$(curl -s -X POST -H 'Content-Type: application/json' \
    -d "{\"username\":\"owner\",\"password\":\"$PASSWORD\"}" "$BASE/api/v1/auth/login")
TOKEN=$(printf '%s' "$LOGIN" | json_field token)
[ -n "$TOKEN" ] || { echo "FAIL: empty login token: $LOGIN"; exit 1; }
echo "token=${TOKEN:0:8}…"

echo "== AUTH-B: GET /library/albums с сессионным токеном → 200"
CODE=$(curl -s -o build/e2e-auth-albums.json -w '%{http_code}' \
    -H "Authorization: Bearer $TOKEN" "$BASE/api/v1/library/albums")
expect_code "albums with session token" 200 "$CODE"

echo "== AUTH-C: logout → 204, старый токен → 401 invalid_token"
CODE=$(curl -s -o /dev/null -w '%{http_code}' -X POST \
    -H "Authorization: Bearer $TOKEN" "$BASE/api/v1/auth/logout")
expect_code "logout" 204 "$CODE"
CODE=$(curl -s -o build/e2e-auth-old.json -w '%{http_code}' \
    -H "Authorization: Bearer $TOKEN" "$BASE/api/v1/library/albums")
expect_code "old token after logout" 401 "$CODE"
expect_error "old token body" "$(cat build/e2e-auth-old.json)" invalid_token

echo "== AUTH-C: logout bootstrap → 204, bootstrap продолжает работать"
CODE=$(curl -s -o /dev/null -w '%{http_code}' -X POST \
    -H "Authorization: Bearer $BOOTSTRAP" "$BASE/api/v1/auth/logout")
expect_code "bootstrap logout" 204 "$CODE"
CODE=$(curl -s -o /dev/null -w '%{http_code}' \
    -H "Authorization: Bearer $BOOTSTRAP" "$BASE/api/v1/library/albums")
expect_code "bootstrap after logout" 200 "$CODE"

echo "== AUTH-A: повторный login → 200"
LOGIN2=$(curl -s -X POST -H 'Content-Type: application/json' \
    -d "{\"username\":\"owner\",\"password\":\"$PASSWORD\"}" "$BASE/api/v1/auth/login")
TOKEN2=$(printf '%s' "$LOGIN2" | json_field token)
[ -n "$TOKEN2" ] || { echo "FAIL: empty second login token: $LOGIN2"; exit 1; }

echo "== AUTH-D: change-password → новый токен, старый → 401, новый → 200"
CHANGED=$(curl -s -X POST -H "Authorization: Bearer $TOKEN2" \
    -H 'Content-Type: application/json' \
    -d "{\"old_password\":\"$PASSWORD\",\"new_password\":\"$NEW_PASSWORD\"}" \
    "$BASE/api/v1/auth/change-password")
NEW_TOKEN=$(printf '%s' "$CHANGED" | json_field token)
[ -n "$NEW_TOKEN" ] || { echo "FAIL: empty changed token: $CHANGED"; exit 1; }
CODE=$(curl -s -o build/e2e-auth-changed-old.json -w '%{http_code}' \
    -H "Authorization: Bearer $TOKEN2" "$BASE/api/v1/library/albums")
expect_code "old token after change-password" 401 "$CODE"
expect_error "old token after change-password body" \
    "$(cat build/e2e-auth-changed-old.json)" invalid_token
CODE=$(curl -s -o /dev/null -w '%{http_code}' \
    -H "Authorization: Bearer $NEW_TOKEN" "$BASE/api/v1/library/albums")
expect_code "new token after change-password" 200 "$CODE"

echo "== AUTH-D: старый пароль не работает, новый работает"
CODE=$(curl -s -o /dev/null -w '%{http_code}' -X POST \
    -H 'Content-Type: application/json' \
    -d "{\"username\":\"owner\",\"password\":\"$PASSWORD\"}" "$BASE/api/v1/auth/login")
expect_code "login with old password" 401 "$CODE"
CODE=$(curl -s -o /dev/null -w '%{http_code}' -X POST \
    -H 'Content-Type: application/json' \
    -d "{\"username\":\"owner\",\"password\":\"$NEW_PASSWORD\"}" "$BASE/api/v1/auth/login")
expect_code "login with new password" 200 "$CODE"

echo "== AUTH-H: пароли не попадают в логи"
if grep -qF "$PASSWORD" "$LOG" "$DATA/logs/server.log" \
    "$LOG_NOPASS" "$DATA_NOPASS/logs/server.log" 2>/dev/null; then
    echo "FAIL: old password found in server logs"; exit 1
fi
if grep -qF "$NEW_PASSWORD" "$LOG" "$DATA/logs/server.log" \
    "$LOG_NOPASS" "$DATA_NOPASS/logs/server.log" 2>/dev/null; then
    echo "FAIL: new password found in server logs"; exit 1
fi

echo "OK"
