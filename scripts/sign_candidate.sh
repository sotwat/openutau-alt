#!/bin/bash
# Prepare an independent Developer ID build. No upload or publication.
set -euo pipefail
: "${OU_IDENTITY:?Set OU_IDENTITY to a Developer ID Application identity}"
[[ "$OU_IDENTITY" == 'Developer ID Application: '* ]] || exit 2
security find-identity -v -p codesigning | grep -F -q "\"$OU_IDENTITY\"" || {
    echo 'Developer ID Application certificate and private key are required.' >&2
    exit 2
}
zipfile=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
output="$(dirname "$zipfile")/signed"
mkdir -p "$output"
test ! -e "$output/$(basename "$zipfile")"
work=$(mktemp -d "$output/.sign.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
ditto -x -k "$zipfile" "$work"
root="$work/$(basename "$zipfile" .zip)"
setup="$root/セットアップ.app"
resources="$setup/Contents/Resources"
payload="$resources/payload"
(cd "$resources"; shasum -a 256 -c SHA256SUMS)
sign() { codesign --force --options runtime --timestamp --sign "$OU_IDENTITY" "$@"; }
cat > "$work/jit.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0"><dict><key>com.apple.security.cs.allow-jit</key><true/></dict></plist>
PLIST
app="$payload/OpenUtau.app"
while IFS= read -r -d '' f; do
    if file -b "$f" | grep -q 'Mach-O'; then sign "$f"; fi
done < <(find "$app/Contents" -type f -print0)
sign --entitlements "$work/jit.plist" "$app"
sign "$payload/OpenUtau Bridge.component"
sign "$payload/openutau-bridge-relay"
sign "$payload/ou-update"
(
    cd "$resources"
    while IFS= read -r line; do shasum -a 256 "${line:66}"; done <SHA256SUMS >manifest.new
    mv manifest.new SHA256SUMS
    shasum -a 256 -c SHA256SUMS
)
sign "$setup"
codesign --verify --deep --strict "$setup"
sed -i '' '/^この版にはAppleのDeveloper ID署名/d' "$root/README.txt"
sh "$(dirname "$0")/archive_macos.sh" "$root" "$output/$(basename "$zipfile")"
