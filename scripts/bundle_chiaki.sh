#!/bin/sh
set -eu
app=${1:?Provide the application bundle}
archive=${2:?Provide the official Chiaki .oudep archive}
expected=b9ebb485f5ffb182b39509ba4d1eca0ebb017528511e6e460b7af937159e37a2
test "$(shasum -a 256 "$archive" | cut -d ' ' -f 1)" = "$expected"
dest="$app/Contents/Resources/Vocoders/chiaki_vocoder_2026.11.1"
mkdir -p "$dest"
for name in vocoder.yaml chiaki_vocoder_2026.11.1.onnx LICENSE NOTICE.txt; do
    unzip -p "$archive" "$name" > "$dest/$name"
done
