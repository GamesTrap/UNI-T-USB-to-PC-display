#!/bin/sh
# Linux amd64 build: build-linux/ut61e-display (Qt 6 window + OBS overlay server) and the decoder test tools.
# Needs g++, pkg-config and the Qt 6 widgets development files (qt6-base-dev). Output goes to build-linux/.
set -e
cd "$(dirname "$0")"
mkdir -p build-linux
g++ -std=c++17 -O2 -fPIC -Wall -Wno-missing-field-initializers -m64 -pthread \
  -o build-linux/ut61e-display src/linux/main_linux.cpp $(pkg-config --cflags --libs Qt6Widgets)
for t in decode_cli framer_test; do
  g++ -std=c++17 -O2 -Wall -Wno-missing-field-initializers -m64 -o build-linux/$t tests/$t.cpp
done
build-linux/framer_test
echo "built build-linux/ut61e-display, decode_cli and framer_test"
