#!/usr/bin/env bash
# Генерация тестовых аудиофикстур (нужен ffmpeg; в dev-shell он есть).
#   scripts/make-fixtures.sh [dir]
# По умолчанию — tests/fixtures/music/.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
dir="${1:-$root/tests/fixtures/music}"

mkdir -p "$dir/Test Artist/Test Album" "$dir/Other Artist"
gen() { ffmpeg -hide_banner -loglevel error -y "$@"; }

gen -f lavfi -i "sine=frequency=440:duration=4" \
    -metadata title="Alpha" -metadata artist="Test Artist" -metadata album="Test Album" \
    -metadata date=2020 -metadata track=1 "$dir/Test Artist/Test Album/01-alpha.flac"
gen -f lavfi -i "sine=frequency=550:duration=3" \
    -metadata title="Beta" -metadata artist="Test Artist" -metadata album="Test Album" \
    -metadata date=2020 -metadata track=2 "$dir/Test Artist/Test Album/02-beta.flac"
gen -f lavfi -i "sine=frequency=660:duration=2" \
    -metadata title="Gamma" -metadata artist="Other Artist" -metadata album="Loose Tracks" \
    -metadata date=2021 -metadata track=1 -codec:a libmp3lame "$dir/Other Artist/03-gamma.mp3"
gen -f lavfi -i "sine=frequency=770:duration=2" \
    -metadata title="Delta" -metadata artist="Other Artist" -metadata album="Loose Tracks" \
    -metadata date=2021 -metadata track=2 "$dir/Other Artist/04-delta.wav"

find "$dir" -type f | sort
