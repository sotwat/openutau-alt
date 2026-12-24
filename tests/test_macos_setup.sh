#!/bin/sh
# Run the packaged installer against a private home, never against live agents.
set -eu
archive=${1:?pass the setup ZIP}
root=$(mktemp -d "${TMPDIR:-/tmp}/ou-setup.XXXXXX")
trap 'rm -rf "$root"' EXIT
clang -fobjc-arc -framework Foundation "$(dirname "$0")/setup_options.m" -o "$root/options"
"$root/options" "$root/fresh" 0 1
for mcp in 0 1; do
    for updates in 0 1; do
        home="$root/existing-$mcp-$updates"
        mkdir -p "$home/Library/LaunchAgents" "$home/Library/OpenUtau/Plugins"
        touch "$home/Library/LaunchAgents/moe.kakaru.openutau-bridge-relay.plist"
        if [ "$mcp" = 1 ]; then touch "$home/Library/OpenUtau/Plugins/OpenUtau.Plugin.McpBridge.dll"; fi
        if [ "$updates" = 1 ]; then touch "$home/Library/LaunchAgents/moe.kakaru.openutau-au-update.plist"; fi
        "$root/options" "$home" "$mcp" "$updates"
    done
done
ditto -xk "$archive" "$root/unpacked"
cd "$root"/unpacked/OpenUtau-Alt-*
test ! -e README.pdf
test ! -e README.md
test -s 'README.txt'
codesign --verify --deep --strict セットアップ.app
export OPENUTAU_INSTALL_TEST=1 OPENUTAU_INSTALL_HOME="$root/test home"
target=$OPENUTAU_INSTALL_HOME
res="$PWD/セットアップ.app/Contents/Resources"
export OU_ENABLE_MCP=1 OU_CHECK_UPDATE=1
sh "$res/install.sh"
cd "$target"
app='Applications/OpenUtau Alt.app'
lib='Library/Application Support/OpenUtau Bridge'
plugin='Library/OpenUtau/Plugins/OpenUtau.Plugin.McpBridge.dll'
prefs='Library/OpenUtau/prefs-plus.json'
"$root/options" "$target" 1 1
test -f "$plugin"
test -x "$lib/ou-update"
"$lib/ou-update" --test "$(cat "$res/payload/version")"
printf 'old app' > "$app/fixture"
printf 'old component' > 'Library/Audio/Plug-Ins/Components/OpenUtau Bridge.component/fixture'
printf 'old relay' > "$lib/openutau-bridge-relay"
printf 'old plugin' > "$plugin"
printf '{"Test":"preserve","Beta":true}' > "$prefs"
mkdir -p Library/OpenUtau/Singers/test "$root/fault"
echo singer > Library/OpenUtau/Singers/test/file
snapshot() {
    find Library "$app" -type f -exec shasum -a 256 {} + | LC_ALL=C sort
}
snapshot > "$root/original"
# Fail after staging both the relay and updater.
cat > "$root/fault/plutil" <<'SH'
#!/bin/sh
if [ "$2" = StartInterval ]; then echo injected-failure >&2; exit 9; fi
exec /usr/bin/plutil "$@"
SH
chmod +x "$root/fault/plutil"
if PATH="$root/fault:$PATH" sh "$res/install.sh" > "$root/error" 2>&1; then exit 1; fi
grep injected-failure "$root/error"
grep '元に戻しました' "$root/error"
snapshot > "$root/restored"
cmp "$root/original" "$root/restored"
echo 'Rollback identical'
OU_ENABLE_MCP=0 OU_CHECK_UPDATE=0 sh "$res/install.sh"
"$root/options" "$target" 0 0
test ! -e "$plugin"
test ! -e "$lib/ou-update"
test ! -e "$app/fixture"
test "$(plutil -extract Test raw "$prefs")" = preserve
test "$(cat Library/OpenUtau/Singers/test/file)" = singer
snapshot > "$root/before"
echo invalid >> "$res/payload/version"
if sh "$res/install.sh" > "$root/error" 2>&1; then exit 1; fi
grep 'Package verification failed' "$root/error"
snapshot > "$root/after"
cmp "$root/before" "$root/after"
echo 'Setup checks passed'
