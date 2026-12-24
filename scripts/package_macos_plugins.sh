#!/bin/sh
set -eu
root=$(mktemp -d)
trap 'rm -rf "$root"' EXIT
name=OpenUtau-Alt-v0.1.0-macos-arm64-plugins
mkdir -p "$root/$name" dist
for fmt in clap vst3; do
    out="$root/$name/OpenUtau Bridge.$fmt"
    ditto "build/assets/OpenUtau Bridge.$fmt" "$out"
    codesign --force --deep --sign - --timestamp=none "$out"
    codesign --verify --deep --strict "$out"
    test "$(lipo -archs "$out/Contents/MacOS/OpenUtau Bridge")" = arm64
done
cp LICENSE "$root/$name/BRIDGE_LICENSE.txt"
for lib in clap clap-wrapper r8brain xxhash;do
    cp "libs/$lib/LICENSE" "$root/$name/$lib-LICENSE.txt"
done
cp libs/json/LICENSE.MIT "$root/$name/json-LICENSE.txt"
cp build/cpm/vst3sdk/LICENSE.txt "$root/$name/VST3-LICENSE.txt"
cat >"$root/$name/README.txt" <<'EOF'
OpenUtau Alt の追加プラグイン（Apple Silicon Mac・検証版）
Logic Proのみを使う場合、このZIPは不要です。先にMac用セットアップを実行し、中継を起動してください。
Finderの「移動」→「フォルダへ移動」で下記を開き、利用する形式をコピーします。フォルダがなければ作成してください。
OpenUtau Bridge.vst3 → ~/Library/Audio/Plug-Ins/VST3/
OpenUtau Bridge.clap → ~/Library/Audio/Plug-Ins/CLAP/
DAWで再スキャン後、音源トラックにどちらか一方を挿し、OpenUtau Altのツール → DAW Integration で接続します。
EOF
ditto -c -k --norsrc --noextattr --noacl --keepParent "$root/$name" "dist/$name.zip"
(cd dist && shasum -a 256 "$name.zip" >"$name.zip.sha256")
