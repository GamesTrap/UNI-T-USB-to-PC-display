# UT61E Display

Shows live readings from a UNI-T UT61E or UT161E multimeter in a window for OBS. Also works with the UNI-T UT161E (and UT61E+), which use a different protocol; it is detected automatically.

- `build.sh` builds `build/UT61E-Display.exe` on Linux with `g++-mingw-w64-i686`.
- `build-linux.sh` builds the Linux amd64 program `build-linux/uni-t-display` (Qt 6 window, same overlay) with `g++`, `pkg-config` and `qt6-base-dev`.
  Run it with `build-linux/uni-t-display`; see [README-linux.md](README-linux.md) for options, cable access and settings.
- `src/decoder.h` decodes meter packets, `src/link.h` reads the cable, `src/main.cpp` is the window.
- `tests/` holds the decoder tests and the simulated meter and USB cable. `test_decoder.py` compares against
  `es51922.py` from https://github.com/pklaus/ut61e_python, which is not included.

`Options` > `Maximum reading rate` caps how often a UT161E / UT61E+ is asked for a reading; the real rate is lower, the title bar shows it. The plain UT61E sends by itself, so the setting does nothing for it.

Settings are kept in `Uni-T config.ini` next to the program. `Help` shows the version and switches `cable-log.txt` on (off by default).
Cables: UNI-T USB (WCH CH9325 / Hoitek HE2325U, CP2110, or CH9329), or any COM port with an RS232 cable (19200 baud, 7O1).
In REL mode the meter sends the actual value, not the difference shown on its screen.

`src/web.h` serves the overlay at http://127.0.0.1:6161/ (`/meter` and `/graph` show one panel) for an OBS Browser source.
It listens on this computer only. `tests/web_test.js` opens those pages in Chromium.
![Alt text describing the screenshot](preview.jpg)
