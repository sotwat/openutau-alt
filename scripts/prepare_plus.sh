#!/bin/sh
set -eu

repo=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
source_dir=${OPENUTAU_SOURCE:?Set OPENUTAU_SOURCE to a checkout of OpenUtau 0.1.577.8-alpha.}
test "$(git -C "$source_dir" rev-parse HEAD)" = c5a847be108eb406f83d8d4ca7b24b2433bebbc4 || {
    echo 'Expected OpenUtau 0.1.577.8-alpha (c5a847b).' >&2
    exit 1
}
git -C "$source_dir" diff --quiet && git -C "$source_dir" diff --cached --quiet || {
    echo 'Use a clean, dedicated source checkout.' >&2
    exit 1
}
patch="$repo/patches/openutau-alt-0.1.577.8-alpha.patch"
git -C "$source_dir" apply --check --whitespace=nowarn "$patch"
git -C "$source_dir" apply --whitespace=nowarn "$patch"
