#!/bin/sh
set -eu

repo=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
source_dir=${OPENUTAU_SOURCE:?Set OPENUTAU_SOURCE to a checkout of OpenUtau 0.1.576.}
official_app=${OPENUTAU_OFFICIAL_APP:-/Applications/OpenUtau.app}
output_app=${OPENUTAU_PINCH_APP:?Set OPENUTAU_PINCH_APP to a new .app path.}
dotnet=${DOTNET:-dotnet}


if [ ! -d "$official_app" ] && [ -d "/Applications/OpenUtau Alt.app" ]; then
    official_app="/Applications/OpenUtau Alt.app"
elif [ ! -d "$official_app" ] && [ -d "/Applications/OpenUtau AU.app" ]; then
    official_app="/Applications/OpenUtau AU.app"
fi

test "$(uname -m)" = arm64 || { echo 'Build on Apple Silicon.' >&2; exit 1; }
test "$(git -C "$source_dir" rev-parse HEAD)" = bc194b6fe4897427a73066390b286e11205fd10f || {
    echo 'Expected official OpenUtau 0.1.576 source.' >&2
    exit 1
}
test ! -e "$output_app" || { echo "Output already exists: $output_app" >&2; exit 1; }
official_hash=$(shasum -a 256 "$official_app/Contents/MacOS/OpenUtau.dll" | awk '{print $1}')
test "$official_hash" = 6c5af2c95a99e78e3895c4f7e4d87a83f7d56fe14b13abf6ef44d12022f0dda9 || \
test "$official_hash" = e4bde0f69a5beebf05406f54481eae06f62eebed45bc0ed732eca0c5ae4f291d || \
test "$official_hash" = 13cecb400a0d5a44b7fd5791393d1e72d1df02569ece26c6549698ae39077819 || \
test "$official_hash" = 67dec9dea9f1302a72420236246c619e797772521bb7acc8ff9fbbf983f6d7ae || \
test "$official_hash" = 98d4b520cddcd1182663da0d3b86bfd63fdd6ae69ee3c988c10bd11d39a3ff8f || \
test "$official_hash" = fd81ab35c3691715da0feaa8308dd534552df79e1e48ed012a95ea5add644855 || \
test "$official_hash" = 4a74a2357a16d34f1da2ceedefd71b312ad25307aacb19b076dcb455ae9b5e68 || \
test "$official_hash" = 4e0d79277bd042561ada984b177d9c65f35703b6890c923a19e335db59cb2400 || \
test "$official_hash" = 1b3fa0bf68160970f6f83d3233efdca52269538ff7c9780cedb0688de3125875 || \
test "$official_hash" = 622343e85d8728445b990ce4053b1883f471f25d263f8b0f82340151614b5451 || \
test "$official_hash" = e44e2c12cf4686668a06153d4d191397a935b1598fed50bda9161aadb6d42e6c || \
test "$official_hash" = 721d280152da239995f4b5fcee4f734ae7ab31de2c4c358d8d5e3dfcf0c8a147 || \
test "$official_hash" = 7e02c12ad8746464dc44ab1bd84b3644d0d4835fc88c68a8c3c4d97392f3b20c || \
test "$official_hash" = 776f6f024570b3569c5a4049080451f706c923272819ed5bf67b84bc72ef6ea3 || \
test "$official_hash" = 6cd1778d136f9fb58e6c05fda0e84abdca0527b4a765a08a662e90fabb5285a2 || \
test "$official_hash" = d782462ac40fdec5bc4c203e22952798d98f94ea42eef864ac4284aa1861b7b8 || \
test "$official_hash" = d977ed29622347b1def191d9f238dad1de85a13671bcc228273d8d76a3b3870f || \
test "$official_hash" = 5bd2f3649105154c0f2fcf6cfa9ef5303362078aea371d4d2761ba5dcdc40365 || \
test "$official_hash" = daba751e75f94524d2f81f33e7b3aa1c8b83fc191db949baed998947e512c4a3 || \
test "$official_hash" = 9374fd22464424c4c998e9c754eba2da61d49f7872c3450608df0ef80578079e || {
    echo 'Expected official or current OpenUtau AU 0.1.576 app.' >&2
    exit 1
}

sh "$repo/scripts/prepare_plus.sh"

(
    cd "$source_dir"
    "$dotnet" publish OpenUtau -c Release -r osx-arm64 --self-contained true -m:1 \
        -p:Version=0.1.576 -p:AssemblyVersion=0.1.576 -p:FileVersion=0.1.576 \
        -p:RuntimeFrameworkVersion=10.0.13 \
        -v:quiet
)

ditto "$official_app" "$output_app"
ditto "$source_dir/OpenUtau/bin/Release/net10.0/osx-arm64/publish/." \
    "$output_app/Contents/MacOS/"
clang -dynamiclib -fobjc-arc -fblocks -framework AppKit -arch arm64 -mmacosx-version-min=12.0 \
    ${OPENUTAU_PINCH_DEBUG:+-DOPENUTAU_PINCH_DEBUG} \
    "$repo/native/openutau_pinch_axis.m" \
    -o "$output_app/Contents/MacOS/libOpenUtauPinchAxis.dylib"
python3 "$repo/scripts/configure_macos_documents.py" "$output_app"
"$repo/scripts/stage_macos_autotuning.sh" "$output_app"
clang -fobjc-arc -framework AppKit -framework CoreServices -arch arm64 -mmacosx-version-min=12.0 \
    "$repo/native/openutau_file_associations.m" -o "$output_app/Contents/MacOS/openutau-register-files"
codesign --force --deep --sign - "$output_app"
codesign --verify --deep --strict "$output_app"
echo "Built $output_app"
