#!/bin/sh
# Linux amd64 build: build-linux/ut61e-display (GTK3 window + OBS overlay server) and the decoder test tools.
# Needs g++, pkg-config, libgtk-3-dev (gtk3 + cairo + pango). Output goes to build-linux/.
set -e
cd "$(dirname "$0")"
mkdir -p build-linux
g++ -std=c++17 -O2 -Wall -Wno-missing-field-initializers -m64 -pthread \
  -o build-linux/ut61e-display src/linux/main_linux.cpp $(pkg-config --cflags --libs gtk+-3.0 pangocairo glib-2.0)
for t in decode_cli framer_test; do
  g++ -std=c++17 -O2 -Wall -Wno-missing-field-initializers -m64 -o build-linux/$t tests/$t.cpp
done
build-linux/framer_test
echo "built build-linux/ut61e-display, decode_cli and framer_test"
