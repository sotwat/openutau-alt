#!/bin/sh
# Keep the extended signatures of managed assemblies. Without these, codesign
# rejects the editor after extraction. Discard unrelated AppleDouble records.
set -eu
src=$1
dest=$2
work=$(mktemp -d "$(dirname "$dest")/.archive.XXXXXX")
trap 'rm -rf "$work"' EXIT
ditto -c -k --sequesterRsrc --keepParent "$src" "$work/package.zip"
python3 - "$work/package.zip" <<'PY'
import subprocess, sys, zipfile
path = sys.argv[1]
with zipfile.ZipFile(path) as archive:
    discard = []
    for entry in archive.infolist():
        if not entry.filename.startswith('__MACOSX/') or entry.is_dir():
            continue
        if b'com.apple.cs.CodeDirectory' not in archive.read(entry):
            name = entry.filename.encode('utf-8' if entry.flag_bits & 2048 else 'cp437')
            discard.append(name)
if discard:
    subprocess.run(['/usr/bin/zip','-q','-d',path,*discard],check=True)
PY
mv "$work/package.zip" "$dest"
