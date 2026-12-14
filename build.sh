#!/bin/sh
# Builds AniKawaii.vpk. Needs $VITASDK. The SDK's packer cannot handle spaces in paths,
# so the sources are built from a temporary directory.
set -e
cd "$(dirname "$0")"
: "${VITASDK:?Set VITASDK to your VitaSDK directory}"
export PATH="$VITASDK/bin:$PATH"
TMP=$(mktemp -d /tmp/anikawaii.XXXXXX)
trap 'rm -rf "$TMP"' EXIT
cp -R CMakeLists.txt src assets sce_sys "$TMP/"
cmake -S "$TMP" -B "$TMP/build" >/dev/null
cmake --build "$TMP/build" -j 8
cp "$TMP/build/AniKawaii.vpk" .
echo "Done: $(pwd)/AniKawaii.vpk"
