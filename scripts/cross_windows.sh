#!/bin/bash
set -e
export PATH="${LLVM_MINGW_ROOT:-$PWD/build/llvm}/bin:$PATH"
a=${1:?x86_64 or aarch64}
case "$a" in x86_64|aarch64) ;; *) exit 2;; esac
t=$a-w64-mingw32
d=build/w-$a
cmake -S . -B $d -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=$a -DCMAKE_C_COMPILER=$t-clang -DCMAKE_CXX_COMPILER=$t-clang++ -DCMAKE_RC_COMPILER=$t-windres -DCMAKE_BUILD_TYPE=Release -DCMAKE_SHARED_LINKER_FLAGS=-static -DCMAKE_MODULE_LINKER_FLAGS=-static -DCMAKE_CXX_FLAGS="-include exception -Wno-unknown-pragmas -D_WIN32_WINNT=0x0A00" -DBUILD_TESTING=OFF
cmake --build $d --target openutau-vst-bridge_clap openutau-vst-bridge_vst3 -j 6
