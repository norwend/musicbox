#!/usr/bin/env bash
# lan-check.sh — проверка, что musicbox-server доступен с телефона в LAN.
#   PORT=18080 scripts/lan-check.sh
set -uo pipefail
PORT="${PORT:-18080}"
cd "$(dirname "$0")/.."

echo "== LAN-адреса этой машины"
ip -4 addr show | awk '/inet / && $2 !~ /^127\./ {print "  " $2 " (" $NF ")"}'
LAN_IP="$(hostname -I 2>/dev/null | awk '{print $1}')"
echo "LAN IP: ${LAN_IP:-не определён}"

echo "== слушается ли порт $PORT"
if ss -ltnp 2>/dev/null | grep -q ":$PORT "; then
    ss -ltnp 2>/dev/null | grep ":$PORT "
else
    echo "  ПОРТ НЕ СЛУШАЕТСЯ — сервер не запущен или упал"
    echo "  запуск: nix develop path:\$PWD/infra#server -c bash -c \\"
    echo "    './build/server/musicbox-server --library tests/fixtures/music \\"
    echo "       --data build/manual --host 0.0.0.0 --port $PORT --no-auth'"
fi

echo "== healthz локально"
curl -sf -m 3 "http://127.0.0.1:$PORT/api/v1/healthz" >/dev/null 2>&1 \
    && echo "  OK" || echo "  FAIL (сервер не отвечает на localhost)"

echo "== healthz по LAN-IP"
if [ -n "${LAN_IP:-}" ]; then
    curl -sf -m 3 "http://$LAN_IP:$PORT/api/v1/healthz" >/dev/null 2>&1 \
        && echo "  OK" || echo "  FAIL (локально работает, снаружи нет → firewall/AP isolation)"
fi

echo "== firewall (nftables; возможны права sudo)"
if command -v nft >/dev/null 2>&1; then
    if sudo -n true 2>/dev/null; then
        sudo -n nft list ruleset 2>/dev/null | grep -q "dport $PORT" \
            && echo "  явное правило для $PORT найдено" \
            || echo "  явных правил для $PORT нет (на NixOS добавьте networking.firewall.allowedTCPPorts)"
    else
        echo "  нет sudo без пароля — проверьте вручную: sudo nft list ruleset | grep $PORT"
    fi
fi

echo
echo "Проверьте с телефона в Safari (та же Wi-Fi, не guest):"
echo "  http://${LAN_IP:-<LAN-IP>}:$PORT/api/v1/healthz"
echo "  → ожидается JSON {\"status\":\"ok\",...}"
echo "Стрим (при --no-auth):"
echo "  http://${LAN_IP:-<LAN-IP>}:$PORT/api/v1/tracks/1/stream"
