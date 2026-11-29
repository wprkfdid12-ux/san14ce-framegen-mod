#!/bin/sh
# 프레임 생성 모드 설치기 윈도우 빌드 (llvm-mingw)
set -e
L=${LLVM:-/home/claude/ext/llvm/llvm-mingw-20261020-ucrt-ubuntu-22.04-x86_64}/bin
OUT=${OUT:-/home/claude/fgsetup/out}
mkdir -p "$OUT"
(cd res && "$L/x86_64-w64-mingw32-windres" -c 65001 res.rc -O coff -o "$OUT/res.o")
"$L/x86_64-w64-mingw32-clang++" -std=c++17 -O2 -Wall -Wno-unused-function -Wno-unused-variable -Wno-misleading-indentation -municode -mwindows -static -static-libgcc -static-libstdc++ \
  -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -DNOMINMAX \
  -o "$OUT/FrameGenSetup.exe" win_main.cpp "$OUT/res.o" \
  -lgdiplus -lwinhttp -lshlwapi -lshell32 -lole32 -luuid -lcomdlg32 -lgdi32 -luser32 -ladvapi32
"$L/llvm-strip" "$OUT/FrameGenSetup.exe"
ls -la "$OUT/FrameGenSetup.exe"
