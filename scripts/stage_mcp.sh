#!/bin/sh
set -eu
repo=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
src="$repo/third_party/mcp-bridge"
out="$repo/build/mcp-release"
export DOTNET_ROOT="${DOTNET_ROOT:-$repo/build/openutau-update/dotnet}"
"$DOTNET_ROOT/dotnet" build "$src/src/OpenUtau.Plugin.McpBridge/OpenUtau.Plugin.McpBridge.csproj" \
 -c Release -o "$out" -p:BaseIntermediateOutputPath="$out/obj/" \
 "-p:OpenUtauCorePath=$1/Contents/MacOS/OpenUtau.Core.dll" -p:OpenUtauBaseline=0.1.576
cp "$out/OpenUtau.Plugin.McpBridge.dll" "$2/payload/"
cp "$src/LICENSE" "$3/MCP-LICENSE.txt"
(cd "$src" && /usr/bin/zip -qr "$3/MCP-source.zip" LICENSE README.md src -x '*/bin/*' '*/obj/*')
