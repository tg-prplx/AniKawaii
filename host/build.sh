#!/bin/sh
# Desktop test build (macOS / Linux with ffmpeg, curl, freetype, libjpeg dev packages).
set -e
cd "$(dirname "$0")/.."
export PKG_CONFIG_PATH="/opt/homebrew/opt/curl/lib/pkgconfig:$PKG_CONFIG_PATH"
F="-std=c++17 -O2 -g -Wall -Wextra ${SAN} $(pkg-config --cflags libavcodec libavutil libcurl freetype2 libjpeg)"
L="$(pkg-config --libs libavcodec libavutil libcurl freetype2 libjpeg)"
OUT="${OUT:-host_build}"; mkdir -p "$OUT"
CORE="src/json.cpp src/net.cpp src/api.cpp src/media.cpp src/player.cpp host/plat_host.cpp host/codec_host.cpp"
c++ $F $CORE host/test_core.cpp $L -o "$OUT/test_core"
[ -f host/preview.cpp ] && c++ $F $CORE src/ui.cpp src/store.cpp src/images.cpp src/app.cpp host/gfx_host.cpp host/preview.cpp $L -o "$OUT/preview" || true
