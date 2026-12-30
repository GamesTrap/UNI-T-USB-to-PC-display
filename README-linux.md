# UT61E Display for Linux

Same program as the Windows build (UT61E and UT161E/UT61E+ meters, live display, graph, OBS overlay), written with GTK 3, Cairo and Pango.
The decoder (`src/decoder.h`) is shared; the Linux code is in `src/linux/`.

## Build

    sudo apt install g++ pkg-config libgtk-3-dev      # or the equivalent on your distribution
    ./build-linux.sh                                  # writes build-linux/ut61e-display

## Run

    build-linux/ut61e-display                  # window + overlay
    build-linux/ut61e-display --headless       # no window, only the overlay server
    build-linux/ut61e-display --connect /dev/ttyUSB0   # or --connect USB-HID

Settings are kept in `~/.config/ut61e-display/Uni-T config.ini` (same keys as on Windows), the cable log in `cable-log.txt` next to it.
The overlay is at http://127.0.0.1:6161/ (`/meter` and `/graph` show one panel) for an OBS Browser source. Without a display the program
starts without a window, so it also runs over SSH or as a service.

## Cable access

- USB cables (CH9325/HE2325U, CP2110, CH9329) are read through `/dev/hidraw*`. Install `99-ut61e.rules` (instructions inside) so your user may open them, then replug.
- RS232 / USB serial adapters are `/dev/ttyUSB*` or `/dev/ttyACM*`; add yourself to the `dialout` (or `uucp`) group for those.
- The window says "no permission" when the device exists but can't be opened.

## Window

Right-click for the menu (same as the menu bar). Keys: `G` graph, `C` clear graph, `T` always on top, `F11` / double-click hide the title bar
(the window is then see-through if your desktop has a compositor; drag anywhere to move, drag the edges to resize), `Esc` leaves that mode.

## Not tested

Built and run against a simulated meter on a pseudo terminal, with pages rendered over the web server. The hidraw code for the real cables
(feature reports, report layout, the UT161E settings) mirrors the Windows code but has not been tried with hardware.
