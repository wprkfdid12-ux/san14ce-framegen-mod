#!/bin/sh
# 9단계 빌드 (llvm-mingw 20261020) — 대리 xinput1_3 (R4 그대로) + DX12 화면판 층 + 스트림라인(DLSS) + FidelityFX(FSR) 프레임 생성
set -e
L=${LLVM:-/home/claude/ext/llvm/llvm-mingw-20261020-ucrt-ubuntu-22.04-x86_64}/bin
OUT=${OUT:-/home/claude/dlss/out12}
FFX=${FFX:-/home/claude/ext/ffx/FidelityFX-SDK-2.4.0/Kits/FidelityFX}
mkdir -p "$OUT/SAN14_DLSS"
CXX="$L/x86_64-w64-mingw32-clang++"
CC="$L/x86_64-w64-mingw32-clang"
FLAGS="${XFLAGS} -O2 -Wall -Wno-unused-function -Wno-missing-braces -Wno-unused-variable -Wno-unknown-pragmas -Wno-unused-but-set-global -fno-exceptions -static -static-libgcc"
$CXX $FLAGS -shared -o "$OUT/xinput1_3.dll" proxy_xinput.cpp xinput1_3.def -Wl,--kill-at
$CC -O2 -c slots3.c -o "$OUT/slots3.o"
$CXX $FLAGS -std=c++17 -I/home/claude/ext/sl/include -I$FFX/api/include -I$FFX/framegeneration/include -shared -Wl,--exclude-all-symbols -o "$OUT/SAN14_DLSS/SAN14_DLSS.dll" layer.cpp "$OUT/slots3.o" \
    -lpsapi -lgdi32 -luser32 -lntdll -lole32 -lwindowscodecs -lgdiplus
"$L/llvm-strip" "$OUT/xinput1_3.dll" "$OUT/SAN14_DLSS/SAN14_DLSS.dll"
ls -la "$OUT" "$OUT/SAN14_DLSS"
