#!/bin/sh
# Fetch the Vosk speech-recognition model the web build serves from its
# own origin (gameplay must work offline: nothing is fetched from a third
# party at play time). vosk-model-small-en-us-0.15, Apache-2.0, ~40MB,
# the same model the Mac build's README uses. Pinned by checksum.
#
# Leaves the unpacked model in web/models/vosk-model-small-en-us-0.15
# (tools/make_grammar.py reads its vocabulary) and `make web` packs it
# into the .tar.gz that vosk-browser loads.
#
# Not checked in (see .gitignore): it's large and reproducible.
set -eu

NAME=vosk-model-small-en-us-0.15
SHA256=30f26242c4eb449f948e42cb302dd7a686cb29a3423a8367f99ff41780942498
DEST=${1:-$(dirname "$0")/../web/models}

[ -d "$DEST/$NAME" ] && exit 0
mkdir -p "$DEST"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
echo "fetching $NAME"
curl -fsSL -o "$tmp/model.zip" "https://alphacephei.com/vosk/models/$NAME.zip"
echo "$SHA256  $tmp/model.zip" | sha256sum -c - >/dev/null
unzip -q "$tmp/model.zip" -d "$tmp"
mv "$tmp/$NAME" "$DEST/$NAME"
