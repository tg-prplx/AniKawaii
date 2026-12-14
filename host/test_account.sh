#!/bin/sh
# Builds and runs the account tests against the local fake server. Needs python3 and openssl.
set -e
cd "$(dirname "$0")/.."
OUT="${OUT:-host_build}"; mkdir -p "$OUT/fake"
export PKG_CONFIG_PATH="/opt/homebrew/opt/curl/lib/pkgconfig:$PKG_CONFIG_PATH"
[ -f "$OUT/fake/cert.pem" ] || openssl req -x509 -newkey rsa:2048 -nodes -days 30 -subj /CN=localhost -addext subjectAltName=DNS:localhost \
    -keyout "$OUT/fake/key.pem" -out "$OUT/fake/cert.pem" 2>/dev/null
cp assets/* "$OUT/fake/"; cat "$OUT/fake/cert.pem" >> "$OUT/fake/cacert.pem"
F="-std=c++17 -O1 -g -Wall -Wextra ${SAN} -DANI_HOSTS=\"https://localhost:8443\" $(pkg-config --cflags libavcodec libavutil libcurl freetype2 libjpeg)"
L="$(pkg-config --libs libavcodec libavutil libcurl freetype2 libjpeg)"
c++ $F src/json.cpp src/net.cpp src/api.cpp src/store.cpp host/plat_host.cpp host/test_account.cpp $L -o "$OUT/test_account"
c++ $F src/json.cpp src/net.cpp src/api.cpp src/media.cpp src/player.cpp src/ui.cpp src/store.cpp src/images.cpp src/app.cpp host/plat_host.cpp host/codec_host.cpp host/gfx_host.cpp host/preview.cpp $L -o "$OUT/preview_account"
python3 host/fake_account.py 8443 "$OUT/fake/cert.pem" "$OUT/fake/key.pem" & P=$!
trap 'kill $P' EXIT
sleep 1
"$OUT/test_account" "$OUT/account_data/" "$OUT/fake/"
[ -z "$SHOTS" ] || "$OUT/preview_account" "$SHOTS" account "$OUT/preview_data/" "$OUT/fake/"
