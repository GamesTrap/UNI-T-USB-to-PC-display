#!/bin/sh
# Linux amd64 build of the host-side parts: the packet decoder tools and the framer test.
# The window (src/main.cpp, link.h, web.h) uses Win32 / GDI+ / HID and only builds with build.sh.
# Needs g++. Output goes to build-linux/.
set -e
cd "$(dirname "$0")"
mkdir -p build-linux
for t in decode_cli framer_test; do
  g++ -std=c++17 -O2 -Wall -Wno-missing-field-initializers -m64 -o build-linux/$t tests/$t.cpp
done
build-linux/framer_test
echo "built build-linux/decode_cli and build-linux/framer_test"
