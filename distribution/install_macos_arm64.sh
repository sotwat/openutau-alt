#!/bin/sh
set -eu

package=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
payload="$package/payload"
install_home=${OPENUTAU_INSTALL_HOME:-$HOME}
if [ "$install_home" != "$HOME" ] && [ "${OPENUTAU_INSTALL_TEST:-}" != 1 ]; then
    echo "An alternate install directory is only supported for tests." >&2
    exit 1
fi
test "$(uname -m)" = arm64 || { echo 'This package requires an Apple Silicon Mac.' >&2; exit 1; }
test -d "$payload/OpenUtau.app" || { echo 'Incomplete package: OpenUtau.app is missing.' >&2; exit 1; }
(
    cd "$package"
    shasum -a 256 -c SHA256SUMS
) || { echo 'Package verification failed; installation stopped.' >&2; exit 1; }

for required in "$payload/OpenUtau Bridge.component" "$payload/openutau-bridge-relay"; do
    test -e "$required" || { echo "配布ファイルが不足しています：$required" >&2; exit 1; }
done
codesign --verify --deep --strict "$payload/OpenUtau.app"
codesign --verify --deep --strict "$payload/OpenUtau Bridge.component"
codesign --verify --strict "$payload/openutau-bridge-relay"

app="$install_home/Applications/OpenUtau Alt.app"
component="$install_home/Library/Audio/Plug-Ins/Components/OpenUtau Bridge.component"
relay="$install_home/Library/Application Support/OpenUtau Bridge/openutau-bridge-relay"
agent="$install_home/Library/LaunchAgents/moe.kakaru.openutau-bridge-relay.plist"
prefs="$install_home/Library/OpenUtau/prefs-plus.json"
plugin="$install_home/Library/OpenUtau/Plugins/OpenUtau.Plugin.McpBridge.dll"
backup_root="$install_home/Applications/OpenUtau Bridge Backups"
mkdir -p "$install_home/Applications" "$(dirname "$component")" "$(dirname "$relay")" \
    "$(dirname "$agent")" "$(dirname "$prefs")" "$backup_root"
live=1
if [ "${OPENUTAU_INSTALL_TEST:-}" = 1 ]; then live=0; fi
if [ "$live" = 1 ]; then
    for process in 'Logic Pro' OpenUtau; do
        if pgrep -u "$(id -u)" -x "$process" >/dev/null; then
            echo "$process が起動中です。作業を保存して ⌘Q で終了し、もう一度実行してください。" >&2
            exit 1
        fi
    done
fi
update_agent="$install_home/Library/LaunchAgents/moe.kakaru.openutau-au-update.plist"
helper="$(dirname "$relay")/ou-update"
domain="gui/$(id -u)"
lock="$backup_root/.installing"
if ! mkdir "$lock"; then
    echo "セットアップが実行中か、作業フォルダを作成できません。$lock" >&2
    exit 1
fi
trap 'rmdir "$lock"' EXIT
backup=$(mktemp -d "$backup_root/$(date +%Y%m%d-%H%M%S).XXXXXX")
mkdir "$backup/failed"
# Register only paths that were moved successfully, or did not exist.
# Keep failed files separate so a failed copy never overwrites the old version.
save_item() {
    if [ -e "$1" ] || [ -L "$1" ]; then
        mv "$1" "$backup/${1##*/}"
    else
        touch "$backup/.absent-${1##*/}"
    fi
}
relay_loaded=0
update_loaded=0
new_relay=0
new_update=0
rollback() {
    rc=$?
    trap - EXIT HUP INT TERM
    set +e
    failed=0
    if [ "$new_relay" = 1 ]; then launchctl bootout "$domain" "$agent" || failed=1; fi
    if [ "$new_update" = 1 ]; then launchctl bootout "$domain" "$update_agent" || failed=1; fi
    for path in "$app" "$component" "$relay" "$agent" "$plugin" "$prefs" "$helper" "$update_agent"; do
        old="$backup/${path##*/}"
        if [ ! -e "$old" ] && [ ! -L "$old" ] && [ ! -e "$backup/.absent-${path##*/}" ]; then continue; fi
        if [ -e "$path" ] || [ -L "$path" ]; then
            mv "$path" "$backup/failed/" || { failed=1; continue; }
        fi
        if [ -e "$old" ] || [ -L "$old" ]; then mv "$old" "$path" || failed=1; fi
    done
    if [ "$relay_loaded" = 1 ]; then launchctl bootstrap "$domain" "$agent" || failed=1; fi
    if [ "$update_loaded" = 1 ]; then launchctl bootstrap "$domain" "$update_agent" || failed=1; fi
    if [ "$live" = 1 ]; then /usr/bin/killall AudioComponentRegistrar 2>/dev/null || true; fi
    if [ "$failed" = 0 ]; then echo 'インストールを中止し、変更したファイルを元に戻しました。' >&2
    else echo '復元に失敗した項目があります。再実行せずログと退避先を確認してください。' >&2; fi
    echo "退避先：$backup" >&2
    rmdir "$lock"
    exit "$rc"
}
trap rollback EXIT
trap 'exit 1' HUP INT TERM
if [ "$live" = 1 ]; then
    if launchctl print "$domain/moe.kakaru.openutau-bridge-relay" >/dev/null 2>&1; then
        launchctl bootout "$domain" "$agent"
        relay_loaded=1
    fi
    if launchctl print "$domain/moe.kakaru.openutau-au-update" >/dev/null 2>&1; then
        launchctl bootout "$domain" "$update_agent"
        update_loaded=1
    fi
fi
for item in "$app" "$component" "$relay" "$agent" "$helper" "$update_agent" "$prefs"; do
    save_item "$item"
done
if [ -f "$backup/prefs-plus.json" ]; then
    ditto "$backup/prefs-plus.json" "$prefs"
else
    printf '{"Channel":"alpha","Beta":false}\n' > "$prefs"
fi
case "${OU_ENABLE_MCP:-}" in
    0|1) save_item "$plugin" ;;
esac
if [ "${OU_ENABLE_MCP:-}" = 1 ]; then
    mkdir -p "$(dirname "$plugin")"
    install -m 644 "$payload/OpenUtau.Plugin.McpBridge.dll" "$plugin"
fi
ditto "$payload/OpenUtau.app" "$app"
ditto "$payload/OpenUtau Bridge.component" "$component"
ditto "$payload/openutau-bridge-relay" "$relay"
xattr -dr com.apple.quarantine "$app" "$component" "$relay" 2>/dev/null || true
if xattr -lr "$app" "$component" "$relay" 2>/dev/null | grep -q com.apple.quarantine; then
    echo 'Could not remove quarantine from the installed files.' >&2
    exit 1
fi
codesign --verify --deep --strict "$app"
codesign --verify --deep --strict "$component"
codesign --verify --strict "$relay"
plutil -replace Channel -string alpha "$prefs"
plutil -replace Beta -bool NO "$prefs"

printf '{}' > "$agent"
/usr/libexec/PlistBuddy -c 'Add :Label string moe.kakaru.openutau-bridge-relay' "$agent"
/usr/libexec/PlistBuddy -c 'Add :ProgramArguments array' "$agent"
/usr/libexec/PlistBuddy -c "Add :ProgramArguments:0 string $relay" "$agent"
/usr/libexec/PlistBuddy -c 'Add :RunAtLoad bool true' "$agent"
/usr/libexec/PlistBuddy -c 'Add :KeepAlive bool true' "$agent"
plutil -lint "$agent"

if [ "${OU_CHECK_UPDATE:-0}" = 1 ]; then
    ditto "$payload/ou-update" "$helper"
    codesign --verify --strict "$helper"
    plutil -create xml1 "$update_agent"
    plutil -insert Label -string moe.kakaru.openutau-au-update "$update_agent"
    plutil -insert ProgramArguments -json '[]' "$update_agent"
    plutil -insert ProgramArguments.0 -string "$helper" "$update_agent"
    plutil -insert ProgramArguments.1 -string "$(cat "$payload/version")" "$update_agent"
    plutil -insert StartInterval -integer 86400 "$update_agent"
    plutil -insert RunAtLoad -bool true "$update_agent"
    if [ "${OPENUTAU_INSTALL_TEST:-}" != 1 ]; then
        launchctl bootstrap "$domain" "$update_agent"
        new_update=1
    fi
fi

if [ "${OPENUTAU_INSTALL_TEST:-}" != 1 ]; then
    launchctl bootstrap "$domain" "$agent"
    new_relay=1
    launchctl kickstart -k "gui/$(id -u)/moe.kakaru.openutau-bridge-relay"
    relay_started=false
    for attempt in 1 2 3 4 5; do
        if launchctl print "gui/$(id -u)/moe.kakaru.openutau-bridge-relay" 2>/dev/null | grep -q 'state = running'; then
            relay_started=true
            break
        fi
        sleep 1
    done
    if [ "$relay_started" != true ]; then
        echo '中継を起動できませんでした。' >&2
        exit 1
    fi
    /usr/bin/killall AudioComponentRegistrar 2>/dev/null || true
    validation="$install_home/Library/Logs/OpenUtau-AU-Validation.log"
    mkdir -p "$(dirname "$validation")"
    if ! /usr/bin/auval -v aumu OuBg OuBr >"$validation" 2>&1; then
        echo 'AUの登録・検証に失敗しました。' >&2
        cat "$validation" >&2
        echo "ログ：$validation" >&2
        exit 1
    fi
    if ! grep -q 'AU VALIDATION SUCCEEDED' "$validation"; then
        echo 'AUの検証成功を確認できませんでした。' >&2
        cat "$validation" >&2
        exit 1
    fi
    "$app/Contents/MacOS/openutau-register-files" "$app" || {
        status=$?
        case "$status" in
            5|6) echo "FINDER_DEFAULT_PENDING" >&2 ;;
            *) exit "$status" ;;
        esac
    }
fi
trap - EXIT HUP INT TERM
rmdir "$lock"
rmdir "$backup/failed"
echo "Installed OpenUtau, OpenUtau Bridge AU, and relay for $USER."
echo "OpenUtau: $app"
echo "Backup: $backup"
echo 'Open Logic Pro, insert OpenUtau Bridge on a software instrument track, then connect from OpenUtau > Tools > DAW Integration.'
