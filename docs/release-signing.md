# Apple Silicon用の署名と公証

この手順は配布担当者向けです。通常のビルドはローカル署名です。Developer ID Applicationの証明書と秘密鍵があるMacで次の手順を実行します。署名用の環境変数にはキーチェーンに表示された証明書名を指定します。

```sh
security find-identity -v -p codesigning
archive=OpenUtau-Logic-AU-v0.1.0-macos-arm64-setup.zip
OU_IDENTITY='Developer ID Application: 名前 (Team ID)' bash scripts/sign_candidate.sh "dist/$archive"
python3 tests/test_macos_distribution.py "dist/signed/$archive"
```

次の工程でAppleにZIPを送信します。送信前に非公開の音源・検証データが入っていないことと送信許可を確認し、notarytool用キーチェーンプロファイルを指定します。Acceptedを確認してからステープルします。

```sh
cd dist/signed
xcrun notarytool submit "$archive" --keychain-profile "$OU_NOTARY_PROFILE" --wait
```

```sh
set -e
folder="${archive%.zip}"
ditto -x -k "$archive" .
xcrun stapler staple "$folder/セットアップ.app"
xcrun stapler validate "$folder/セットアップ.app"
spctl --assess --type execute --verbose "$folder/セットアップ.app"
mkdir final
sh ../../scripts/archive_macos.sh "$folder" "final/$archive"
python3 ../../tests/test_macos_distribution.py "final/$archive"
(cd final && shasum -a 256 "$archive" > "$archive.sha256")
```

署名した版でアプリ起動、MCP、AU検証、Logicでの保存・復元を再確認します。公証とGitHub公開は独立した作業です。
