#!/bin/sh
set -eu

repo=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
app=${OPENUTAU_APP:-/Applications/OpenUtau Alt.app}
version=v0.1.0
expected_app_sha=d7f04a27bfcce10169c5408f1ed132d18e273ffd2aca176099e7eb01cb71cb55
expected_dll_sha=6c5af2c95a99e78e3895c4f7e4d87a83f7d56fe14b13abf6ef44d12022f0dda9
expected_core_sha=063af05e01e1b2147f5014c7035a6a2ee876296f8ac459216ccf3ad1c9863cb4
expected_axis_sha=3916c65a4a9d838496e2cedc9a9846c090e61998043bff637e35709ef2d09b31
name="OpenUtau-Alt-${version}-macos-arm64"

name="$name-setup"
test "$#" -eq 0 || { echo "Usage: $0" >&2; exit 2; }

if [ -n "${PLUS_BASE_ZIP:-}" ]; then
    case "$(shasum -a 256 "$PLUS_BASE_ZIP" | cut -d ' ' -f 1)" in
        1c6a4586a398f6fe1f8bd87c8ef6508900ca535118f7a27a4256f682490b48d6|c58afaf85f9748559f6fea89be7b75f1ea9e9024646437bb8bd290fc6302557d|bbab96e2854ba503d2357fa9d035b9076151675ecdb65f44237904114e2caeab) ;;
        *) echo "Unexpected base ZIP" >&2; exit 1 ;;
    esac
    test -s "$repo/build/plus/osx-arm64/OpenUtau.dll"
else
    test -d "$app" || { echo "OpenUtau app not found: $app" >&2; exit 1; }
    actual_app_sha=$(shasum -a 256 "$app/Contents/MacOS/OpenUtau" | awk '{print $1}')
    test "$actual_app_sha" = "$expected_app_sha" || {
        echo "Expected the verified OpenUtau Alt $version (arm64); found a different executable." >&2
        exit 1
    }
    actual_dll_sha=$(shasum -a 256 "$app/Contents/MacOS/OpenUtau.dll" | awk '{print $1}')
    test "$actual_dll_sha" = "$expected_dll_sha" || {
        echo "Expected the verified OpenUtau Alt $version (arm64); found a different OpenUtau.dll." >&2
        exit 1
    }
    actual_core_sha=$(shasum -a 256 "$app/Contents/MacOS/OpenUtau.Core.dll" | awk '{print $1}')
    test "$actual_core_sha" = "$expected_core_sha" || { echo "Vocal-technique core hash mismatch." >&2; exit 1; }
    actual_axis_sha=$(shasum -a 256 "$app/Contents/MacOS/libOpenUtauPinchAxis.dylib" | awk '{print $1}')
    test "$actual_axis_sha" = "$expected_axis_sha" || { echo "Pinch-axis helper hash mismatch." >&2; exit 1; }
    (
        cd "$app/Contents/Resources/AutoTuning"
        shasum -a 256 -c "$repo/distribution/autotuning.sha256"
    )
    cmp "$repo/autotune/run.sh" "$app/Contents/Resources/AutoTuning/run.sh"
    cmp "$repo/autotune/enu.py" "$app/Contents/Resources/AutoTuning/enu.py"
fi
test "$(uname -m)" = arm64 || { echo 'Build on Apple Silicon.' >&2; exit 1; }

cmake -S "$repo" -B "$repo/build" -DCMAKE_BUILD_TYPE=Release
cmake --build "$repo/build" --target openutau-vst-bridge_auv2 openutau-bridge-relay -j 8
test "$(lipo -archs "$repo/build/assets/OpenUtau Bridge.component/Contents/MacOS/OpenUtau Bridge")" = arm64
test "$(lipo -archs "$repo/build/openutau-bridge-relay")" = arm64

dist=${OPENUTAU_DIST_DIR:-"$repo/dist"}
mkdir -p "$dist"
staging_root=$(mktemp -d "$dist/.stage.XXXXXX")
trap 'rm -rf "$staging_root"' EXIT
stage="$staging_root/$name"
setup="$stage/セットアップ.app"
resources="$setup/Contents/Resources"
if [ -n "${PLUS_BASE_ZIP:-}" ]; then
    ditto -xk "$PLUS_BASE_ZIP" "$staging_root"
    [ -d "$stage" ] || mv "$staging_root/OpenUtau-Logic-AU-v0.1.0-macos-arm64-setup" "$stage"
    codesign --verify --deep --strict "$setup"
    app="$resources/payload/OpenUtau.app"
    ditto "$repo/build/plus/osx-arm64/." "$app/Contents/MacOS/"
    clang -fobjc-arc -framework AppKit -framework CoreServices -arch arm64 -mmacosx-version-min=12.0 "$repo/native/openutau_file_associations.m" -o "$app/Contents/MacOS/openutau-register-files"
fi
mkdir -p "$resources/payload" "$setup/Contents/MacOS"
cat > "$setup/Contents/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleIdentifier</key><string>moe.kakaru.openutau-logic-setup</string>
<key>CFBundleName</key><string>OpenUtau Logic Setup</string>
<key>CFBundleDisplayName</key><string>セットアップ</string>
<key>CFBundleExecutable</key><string>Setup</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>0.1.0</string>
<key>CFBundleVersion</key><string>1</string>
<key>LSMinimumSystemVersion</key><string>11.0</string>
<key>NSHighResolutionCapable</key><true/>
</dict></plist>
PLIST
clang -fobjc-arc -fblocks -arch arm64 -mmacosx-version-min=11.0 -framework Cocoa \
    "$repo/distribution/setup_macos.m" -o "$setup/Contents/MacOS/Setup"
[ -n "${PLUS_BASE_ZIP:-}" ] || ditto "$app" "$resources/payload/OpenUtau.app"
python3 "$repo/scripts/configure_macos_documents.py" "$resources/payload/OpenUtau.app"
[ -n "${PLUS_BASE_ZIP:-}" ] || sh "$repo/scripts/bundle_chiaki.sh" "$resources/payload/OpenUtau.app" "${CHIAKI_ARCHIVE:-$repo/build/vocoders/chiaki.oudep}"
codesign --force --deep --sign - --timestamp=none "$resources/payload/OpenUtau.app"
ditto "$repo/build/assets/OpenUtau Bridge.component" "$resources/payload/OpenUtau Bridge.component"
python3 "$repo/scripts/configure_macos_auv2.py" \
    "$repo/build/openutau-vst-bridge_auv2-build-helper-output/auv2_Info.plist" \
    "$resources/payload/OpenUtau Bridge.component/Contents/Info.plist"
ditto "$repo/build/openutau-bridge-relay" "$resources/payload/openutau-bridge-relay"
codesign --force --deep --sign - --timestamp=none "$resources/payload/OpenUtau Bridge.component"
codesign --force --sign - --timestamp=none "$resources/payload/openutau-bridge-relay"
codesign --verify --deep --strict "$resources/payload/OpenUtau Bridge.component"
codesign --verify --strict "$resources/payload/openutau-bridge-relay"

swiftc -target arm64-apple-macos11 "$repo/distribution/update.swift" -o "$resources/payload/ou-update"
codesign --force --sign - --timestamp=none "$resources/payload/ou-update"
printf '%s\n' "$version" > "$resources/payload/version"
[ -n "${PLUS_BASE_ZIP:-}" ] || sh "$repo/scripts/stage_mcp.sh" "$app" "$resources" "$stage"
ditto "$repo/distribution/install_macos_arm64.sh" "$resources/install.sh"
ditto "$repo/distribution/OPENUTAU_LICENSE.txt" "$stage/OPENUTAU_LICENSE.txt"
ditto "$repo/LICENSE" "$stage/BRIDGE_LICENSE.txt"
# A previously packaged base can still contain obsolete top-level guides.
rm -f "$stage/README.md" "$stage/README.pdf" "$stage/SETUP-SHA256.txt"
ditto "$repo/distribution/README.txt" "$stage/README.txt"
(
    cd "$resources"
    shasum -a 256 'payload/OpenUtau.app/Contents/MacOS/OpenUtau' \
        'payload/OpenUtau.app/Contents/MacOS/OpenUtau.dll' \
        'payload/OpenUtau.app/Contents/MacOS/OpenUtau.Core.dll' \
        'payload/OpenUtau.app/Contents/MacOS/libOpenUtauPinchAxis.dylib' \
        'payload/OpenUtau.app/Contents/MacOS/openutau-register-files' \
        'payload/OpenUtau.app/Contents/Info.plist' \
        'payload/OpenUtau Bridge.component/Contents/MacOS/OpenUtau Bridge' \
        'payload/openutau-bridge-relay' > SHA256SUMS
    shasum -a 256 payload/OpenUtau.Plugin.McpBridge.dll payload/ou-update payload/version >> SHA256SUMS
    find payload/OpenUtau.app/Contents/Resources/AutoTuning -type f -print0 |
        xargs -0 shasum -a 256 >> SHA256SUMS
)
codesign --force --sign - --timestamp=none "$setup"
codesign --verify --deep --strict "$setup"
sh "$repo/scripts/archive_macos.sh" "$stage" "$dist/$name.zip"
(cd "$dist" && shasum -a 256 "$name.zip" > "$name.zip.sha256" && cat "$name.zip.sha256")
