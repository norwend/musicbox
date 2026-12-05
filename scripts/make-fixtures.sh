#!/usr/bin/env bash
# Генерация тестовых аудиофикстур (нужен ffmpeg; в dev-shell он есть).
#   scripts/make-fixtures.sh [dir]
# По умолчанию — tests/fixtures/music/.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
dir="${1:-$root/tests/fixtures/music}"

mkdir -p "$dir/Test Artist/Test Album" "$dir/Other Artist" "$dir/Cue Artist/Cue Album" \
         "$dir/Cover Artist/Cover Album" "$dir/Cover Artist/Flac Album"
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

# cue-демо: один FLAC на 30 с, cue режет его на 3 трека по 10 с.
gen -f lavfi -i "sine=frequency=880:duration=30" -ar 44100 -ac 2 \
    "$dir/Cue Artist/Cue Album/cue-demo.flac"
cat > "$dir/Cue Artist/Cue Album/cue-demo.cue" <<'CUE'
PERFORMER "Cue Artist"
TITLE "Cue Album"
FILE "cue-demo.flac" WAVE
  TRACK 01 AUDIO
    TITLE "Part One"
    PERFORMER "Cue Artist"
    INDEX 01 00:00:00
  TRACK 02 AUDIO
    TITLE "Part Two"
    INDEX 01 00:10:00
  TRACK 03 AUDIO
    TITLE "Part Three"
    INDEX 01 00:20:00
CUE

# BUG-5: фикстуры со встроенной обложкой — MP3 (ID3v2 APIC) и FLAC (PICTURE),
# чтобы проверять извлечение обложек сканером в data/art/{album_id}.jpg.
cover="$dir/.cover-art.jpg"
gen -f lavfi -i "color=c=red:s=300x300:d=1" -frames:v 1 "$cover"
gen -f lavfi -i "sine=frequency=440:duration=2" -i "$cover" \
    -map 0:a -map 1:v -c:a libmp3lame -c:v mjpeg -id3v2_version 3 \
    -metadata:s:v title="Album cover" -metadata:s:v comment="Cover (front)" \
    -metadata title="With Art" -metadata artist="Cover Artist" -metadata album="Cover Album" \
    "$dir/Cover Artist/Cover Album/01-with-art.mp3"
gen -f lavfi -i "sine=frequency=660:duration=2" -i "$cover" \
    -map 0:a -map 1:v -c:a flac -c:v copy -disposition:v attached_pic \
    -metadata title="Flac Art" -metadata artist="Cover Artist" -metadata album="Flac Album" \
    "$dir/Cover Artist/Flac Album/01-flac-art.flac"
rm -f "$cover"

find "$dir" -type f | sort
