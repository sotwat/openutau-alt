#!/bin/bash
# Zig 0.14.1. Native host parameters remain available without the X11 editor.
set -eu
arch=${1:?x86_64 or aarch64}
case "$arch" in x86_64|aarch64) ;; *) exit 2;; esac
out="build/l-$arch"
mkdir -p "$out"
"${ZIG:-build/zigpkg/ziglang/zig}" c++ -target "$arch-linux-gnu.2.31" -std=c++20 -O2 -DNDEBUG -shared -fPIC \
  -Isrc -Ilibs/json -Ilibs/xxhash -Ilibs/r8brain -Ilibs/clap/include -Ilibs/clap-wrapper/include \
  src/{log,hash,frame,messages,discovery,reader,socket,connection,audio_store,timeline,session,plugin,bridge_entry,gui_stub}.cpp \
  libs/r8brain/r8bbase.cpp -lpthread -o "$out/OpenUtau Bridge.clap"
