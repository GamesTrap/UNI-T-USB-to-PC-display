#!/bin/sh
# Builds UT61E-Display.exe (32-bit, no runtime needed). Needs g++-mingw-w64-i686.
set -e
cd "$(dirname "$0")"
P=i686-w64-mingw32
mkdir -p build
$P-windres src/app.rc -I src -O coff -o build/app.o
$P-g++ -std=c++17 -O2 -Wall -Wno-missing-field-initializers -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0601 -DWINVER=0x0601 \
  -municode -mwindows -static -s -o build/UT61E-Display.exe src/main.cpp build/app.o \
  -lgdiplus -lgdi32 -lcomdlg32 -lcfgmgr32 -lhid -lws2_32
