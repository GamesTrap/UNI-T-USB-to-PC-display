#!/bin/sh
# Builds UNI-T-Display.exe (32-bit, no runtime needed). Needs g++-mingw-w64-i686.
set -e
cd "$(dirname "$0")"
P=i686-w64-mingw32
mkdir -p build
# the version in src/version.h also goes into the .exe's version information
V=$(sed -n 's/^#define APP_VERSION "\(.*\)"/\1/p' src/version.h)
printf '#define APP_VER_STR "%s"\n#define APP_VER_COMMA %s,0,0\n' "$V" "$(echo "$V" | tr . ,)" > build/version.inc
$P-windres src/app.rc -I src -I build -O coff -o build/app.o
$P-g++ -std=c++17 -O2 -Wall -Wno-missing-field-initializers -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0601 -DWINVER=0x0601 \
  -municode -mwindows -static -s -o build/UNI-T-Display.exe src/main.cpp build/app.o \
  -lgdiplus -lgdi32 -lcomdlg32 -lcfgmgr32 -lhid -lws2_32
