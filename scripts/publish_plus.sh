#!/bin/bash
set -eu
src=${OPENUTAU_SOURCE:?Specify the patched OpenUtau source directory}
rid=${1:?Specify the .NET target RID}
case "$rid" in
win-x64|win-arm64) target=Windows;;
linux-x64|linux-arm64) target=Portable;; # portable CPU ONNX package, including Linux ARM64
osx-arm64) target=OSX;;
*) exit 2;;
esac
dotnet publish "$src/OpenUtau/OpenUtau.csproj" -c Release -r "$rid" --self-contained true -m:1 -p:PlusTarget="$target" -p:EnableWindowsTargeting=true -p:Version=0.1.577.8 -p:AssemblyVersion=0.1.577.8 -p:FileVersion=0.1.577.8 -p:RuntimeFrameworkVersion=10.0.13 -p:PublishReadyToRun=false -p:NuGetAudit=false -v:q -o "${PLUS_BUILD_DIR:?Specify candidate output directory}/$rid"
