#!/bin/sh
# Fetch the Kokoro-82M speech model the web build serves from its own
# origin (see web/tts-worker.js for why it's self-hosted rather than
# loaded from Hugging Face at play time: gameplay must work offline).
#
# Pinned to one revision of onnx-community/Kokoro-82M-v1.0-ONNX
# (Apache-2.0) so a rebuild can't silently change the voice. Only the
# fp16 model (~160MB; see web/tts-worker.js for why that variant) and
# the one voice the game uses are fetched; the repo holds many more.
#
# Not checked in (see .gitignore): it's large and reproducible.
# Usage: tools/fetch_kokoro_model.sh [dest]   (default web/models/kokoro)
set -eu

REPO=onnx-community/Kokoro-82M-v1.0-ONNX
REV=1939ad2a8e416c0acfeecc08a694d14ef25f2231
VOICE=bm_george
DEST=${1:-$(dirname "$0")/../web/models/kokoro}

for f in config.json tokenizer.json tokenizer_config.json \
         onnx/model_fp16.onnx "voices/$VOICE.bin"; do
    if [ -s "$DEST/$f" ]; then continue; fi
    mkdir -p "$DEST/$(dirname "$f")"
    echo "fetching $f"
    curl -fsSL -o "$DEST/$f.part" "https://huggingface.co/$REPO/resolve/$REV/$f"
    mv "$DEST/$f.part" "$DEST/$f"
done
