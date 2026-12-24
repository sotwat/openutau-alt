#!/bin/bash
set -euo pipefail

# The AIO models are non-commercial; this installs locally, without bundling them in AU releases.
version=0.2.0
archive_name="melos-v${version}-macos-arm64-coreml.tar.gz"
archive_sha=da61cb381556f3cbb53d8484e4b21114e90a0b79e6027fea5e216ba85b65ed76
data_dir="$HOME/Library/OpenUtau"
engine_dir="$data_dir/Engines/Melos-$version"
archive="${1:-}"
temp_dir=""
cleanup() { if [ -n "$temp_dir" ]; then rm -rf "$temp_dir"; fi; }
trap cleanup EXIT

if [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
    echo 'This installer requires Apple Silicon macOS.' >&2
    exit 1
fi
for item in Resamplers/melos Resamplers/melos.yaml Wavtools/melos-wavtool; do
    target="$data_dir/$item"
    if [ -e "$target" ] || [ -L "$target" ]; then
        if [ ! -L "$target" ] || [ "$(readlink "$target")" != "$engine_dir/$(basename "$item")" ]; then
            echo "Existing file will not be overwritten: $target" >&2
            exit 1
        fi
    fi
done
mkdir -p "$data_dir/Engines" "$data_dir/Resamplers" "$data_dir/Wavtools"
if [ ! -d "$engine_dir" ]; then
    temp_dir="$(mktemp -d "$data_dir/Engines/.melos-install.XXXXXX")"
    if [ -z "$archive" ]; then
        archive="$temp_dir/$archive_name"
        curl -fL --retry 2 -o "$archive" "https://github.com/openhachimi/hifisampler/releases/download/v$version/$archive_name"
    fi
    actual_sha="$(shasum -a 256 "$archive" | awk '{print $1}')"
    if [ "$actual_sha" != "$archive_sha" ]; then
        echo 'Melos archive checksum does not match the pinned release.' >&2
        exit 1
    fi
    tar -xzf "$archive" -C "$temp_dir"
    chmod +x "$temp_dir/melos/melos" "$temp_dir/melos/melos-wavtool" "$temp_dir/melos/hifiserver"
    "$temp_dir/melos/melos" --version
    mv "$temp_dir/melos" "$engine_dir"
fi
bash "$engine_dir/start.sh" --register-only
ln -sfn "$engine_dir/melos" "$data_dir/Resamplers/melos"
ln -sfn "$engine_dir/melos.yaml" "$data_dir/Resamplers/melos.yaml"
ln -sfn "$engine_dir/melos-wavtool" "$data_dir/Wavtools/melos-wavtool"
echo "Installed Melos $version: $engine_dir"
echo 'OpenUtau AU: CLASSIC > gear > Resampler: melos; Wavtool: convergence or melos-wavtool.'
