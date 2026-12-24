#!/bin/sh
set -eu

repo=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
source_dir=${OPENUTAU_SOURCE:?Set OPENUTAU_SOURCE to a checkout of OpenUtau 0.1.576.}
test "$(git -C "$source_dir" rev-parse HEAD)" = bc194b6fe4897427a73066390b286e11205fd10f || exit 1
git -C "$source_dir" diff --quiet && git -C "$source_dir" diff --cached --quiet || {
    echo 'Use a clean, dedicated source checkout.' >&2
    exit 1
}
patch="$repo/patches/openutau-piano-roll-pinch-0.1.576.patch"
if git -C "$source_dir" apply --check "$patch" 2>/dev/null; then
    git -C "$source_dir" apply "$patch"
elif ! git -C "$source_dir" apply --reverse --check "$patch" 2>/dev/null; then
    echo 'Source differs from the expected patch state.' >&2
    exit 1
fi

guide_patch="$repo/patches/openutau-logic-guide-0.1.576.patch"
if git -C "$source_dir" apply --check "$guide_patch" 2>/dev/null; then
    git -C "$source_dir" apply "$guide_patch"
elif ! git -C "$source_dir" apply --reverse --check "$guide_patch" 2>/dev/null; then
    echo 'Source differs from the expected Logic guide patch state.' >&2
    exit 1
fi

shortcut_patch="$repo/patches/openutau-keyboard-shortcuts-0.1.576.patch"
if git -C "$source_dir" apply --check "$shortcut_patch" 2>/dev/null; then
    git -C "$source_dir" apply "$shortcut_patch"
elif ! git -C "$source_dir" apply --reverse --check "$shortcut_patch" 2>/dev/null; then
    echo 'Source differs from the expected keyboard shortcuts patch state.' >&2
    exit 1
fi

lyrics_patch="$repo/patches/openutau-direct-lyrics-0.1.576.patch"
if git -C "$source_dir" apply --check "$lyrics_patch" 2>/dev/null; then
    git -C "$source_dir" apply "$lyrics_patch"
elif ! git -C "$source_dir" apply --reverse --check "$lyrics_patch" 2>/dev/null; then
    echo 'Source differs from the expected direct lyrics patch state.' >&2
    exit 1
fi

technique_patch="$repo/patches/openutau-vocal-techniques-0.1.576.patch"
if git -C "$source_dir" apply --check "$technique_patch" 2>/dev/null; then
    git -C "$source_dir" apply "$technique_patch"
elif ! git -C "$source_dir" apply --reverse --check "$technique_patch" 2>/dev/null; then
    echo 'Source differs from the expected vocal techniques patch state.' >&2
    exit 1
fi

preview_patch="$repo/patches/openutau-note-move-preview-0.1.576.patch"
if git -C "$source_dir" apply --check "$preview_patch" 2>/dev/null; then
    git -C "$source_dir" apply "$preview_patch"
elif ! git -C "$source_dir" apply --reverse --check "$preview_patch" 2>/dev/null; then
    echo 'Source differs from the expected note move preview patch state.' >&2
    exit 1
fi

gain_patch="$repo/patches/openutau-note-gain-0.1.576.patch"
if git -C "$source_dir" apply --check "$gain_patch" 2>/dev/null; then
    git -C "$source_dir" apply "$gain_patch"
elif ! git -C "$source_dir" apply --reverse --check "$gain_patch" 2>/dev/null; then
    echo 'Source differs from the expected note gain patch state.' >&2
    exit 1
fi

untuned_patch="$repo/patches/openutau-untuned-ust-0.1.576.patch"
if git -C "$source_dir" apply --check "$untuned_patch" 2>/dev/null; then
    git -C "$source_dir" apply "$untuned_patch"
elif ! git -C "$source_dir" apply --reverse --check "$untuned_patch" 2>/dev/null; then
    echo 'Source differs from the expected untuned UST export patch state.' >&2
    exit 1
fi

finder_patch="$repo/patches/openutau-finder-open-0.1.576.patch"
if git -C "$source_dir" apply --check "$finder_patch" 2>/dev/null; then
    git -C "$source_dir" apply "$finder_patch"
elif ! git -C "$source_dir" apply --reverse --check "$finder_patch" 2>/dev/null; then
    echo 'Source differs from the expected Finder activation patch state.' >&2
    exit 1
fi

track_pinch_patch="$repo/patches/openutau-track-pinch-0.1.576.patch"
if git -C "$source_dir" apply --check "$track_pinch_patch" 2>/dev/null; then
    git -C "$source_dir" apply "$track_pinch_patch"
elif ! git -C "$source_dir" apply --reverse --check "$track_pinch_patch" 2>/dev/null; then
    echo 'Source differs from the expected track pinch patch state.' >&2
    exit 1
fi

autotune_patch="$repo/patches/openutau-autotuning-0.1.576.patch"
if git -C "$source_dir" apply --check "$autotune_patch" 2>/dev/null; then
    git -C "$source_dir" apply "$autotune_patch"
elif ! git -C "$source_dir" apply --reverse --check "$autotune_patch" 2>/dev/null; then
    echo 'Source differs from the expected automatic tuning patch state.' >&2
    exit 1
fi

pinch_axis_lock_patch="$repo/patches/openutau-pinch-axis-lock-0.1.576.patch"
if git -C "$source_dir" apply --check "$pinch_axis_lock_patch" 2>/dev/null; then
    git -C "$source_dir" apply "$pinch_axis_lock_patch"
elif ! git -C "$source_dir" apply --reverse --check "$pinch_axis_lock_patch" 2>/dev/null; then
    echo 'Source differs from the expected pinch axis lock patch state.' >&2
    exit 1
fi

audio_pitch_patch="$repo/patches/openutau-audio-pitch-transfer-0.1.576.patch"
if git -C "$source_dir" apply --check "$audio_pitch_patch" 2>/dev/null; then
    git -C "$source_dir" apply "$audio_pitch_patch"
elif ! git -C "$source_dir" apply --reverse --check "$audio_pitch_patch" 2>/dev/null; then
    echo 'Source differs from the expected audio pitch transfer patch state.' >&2
    exit 1
fi

utauv_pitch_patch="$repo/patches/openutau-utauv-autopitch-0.1.576.patch"
if git -C "$source_dir" apply --check "$utauv_pitch_patch" 2>/dev/null; then
    git -C "$source_dir" apply "$utauv_pitch_patch"
elif ! git -C "$source_dir" apply --reverse --check "$utauv_pitch_patch" 2>/dev/null; then
    echo 'Source differs from the expected UtauV Auto Pitch patch state.' >&2
    exit 1
fi

coeiroink_patch="$repo/patches/openutau-coeiroink-0.1.576.patch"
if git -C "$source_dir" apply --check "$coeiroink_patch" 2>/dev/null; then
    git -C "$source_dir" apply "$coeiroink_patch"
elif ! git -C "$source_dir" apply --reverse --check "$coeiroink_patch" 2>/dev/null; then
    echo 'Source differs from the expected COEIROINK patch state.' >&2
    exit 1
fi

restraint_patch="$repo/patches/openutau-autopitch-restraint-0.1.576.patch"
if git -C "$source_dir" apply --check "$restraint_patch" 2>/dev/null; then
    git -C "$source_dir" apply "$restraint_patch"
elif ! git -C "$source_dir" apply --reverse --check "$restraint_patch" 2>/dev/null; then
    echo 'Source differs from the expected Auto Pitch restraint patch state.' >&2
    exit 1
fi

cache_recovery_patch="$repo/patches/openutau-diffsinger-cache-recovery-0.1.576.patch"
if git -C "$source_dir" apply --check "$cache_recovery_patch" 2>/dev/null; then
    git -C "$source_dir" apply "$cache_recovery_patch"
elif ! git -C "$source_dir" apply --reverse --check "$cache_recovery_patch" 2>/dev/null; then
    echo 'Source differs from the expected DiffSinger cache recovery patch state.' >&2
    exit 1
fi

discovery_patch="$repo/patches/openutau-logic-discovery-menus-0.1.576.patch"
if git -C "$source_dir" apply --ignore-space-change --check "$discovery_patch" 2>/dev/null; then
    git -C "$source_dir" apply --ignore-space-change "$discovery_patch"
elif ! git -C "$source_dir" apply --ignore-space-change --reverse --check "$discovery_patch" 2>/dev/null; then
    echo 'Unexpected DAW discovery or piano roll menu source.' >&2
    exit 1
fi

vocoder_patch="$repo/patches/openutau-vocoder-menu-0.1.576.patch"
if git -C "$source_dir" apply --ignore-space-change --check "$vocoder_patch"; then
    git -C "$source_dir" apply --ignore-space-change "$vocoder_patch"
else
    git -C "$source_dir" apply --ignore-space-change --reverse --check "$vocoder_patch"
fi

# Keep the bundled XML signature implementation on the fixed NuGet line.
# The official 0.1.576 source resolves 10.0.11, which is affected by the
# current NuGet advisories; apply this reproducible build-time override after
# the feature patches and before restore/build.
core_project="$source_dir/OpenUtau.Core/OpenUtau.Core.csproj"
if grep -q 'System.Security.Cryptography.Xml" Version="10.0.11"' "$core_project"; then
    sed 's/System.Security.Cryptography.Xml" Version="10.0.11"/System.Security.Cryptography.Xml" Version="10.0.13"/' "$core_project" > "$core_project.plus-tmp"
    mv "$core_project.plus-tmp" "$core_project"
elif ! grep -q 'System.Security.Cryptography.Xml" Version="10.0.13"' "$core_project"; then
    echo 'OpenUtau.Core.csproj has an unexpected System.Security.Cryptography.Xml version.' >&2
    exit 1
fi

midi_patch="$repo/patches/openutau-midi-transfer-0.1.576.patch"
if git -C "$source_dir" apply --check "$midi_patch" 2>/dev/null; then
    git -C "$source_dir" apply "$midi_patch"
else
    git -C "$source_dir" apply --reverse --check "$midi_patch"
fi

git -C "$source_dir" apply --check "$repo/patches/openutau-plus-0.1.576.patch"
git -C "$source_dir" apply "$repo/patches/openutau-plus-0.1.576.patch"
