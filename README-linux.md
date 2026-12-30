# Uni-T Display for Linux (uni-t-display)

Same program as the Windows build (UT61E and UT161E/UT61E+ meters, live display, graph, OBS overlay), written with Qt 6 (Widgets, drawn with QPainter).
The decoder (`src/decoder.h`) is shared; the Linux code is in `src/linux/`.

## Build

    sudo apt install g++ pkg-config qt6-base-dev      # or the equivalent on your distribution
    ./build-linux.sh                                  # writes build-linux/uni-t-display

## Run

    build-linux/uni-t-display                  # window + overlay
    build-linux/uni-t-display --headless       # no window, only the overlay server
    build-linux/uni-t-display --connect /dev/ttyUSB0   # or --connect USB-HID
    build-linux/uni-t-display --web-port 7000  # overlay on another port for this run (1024-65535)

Settings are kept in `~/.config/uni-t-display/Uni-T config.ini` (same keys as on Windows), the cable log in `cable-log.txt` next to it.
`Help` > `Supported Uni-T devices...` lists the meters and cables the program handles.
The overlay port (default 6161) can be changed in `Options` > `OBS web port...` (saved, takes effect at once) or with `--web-port N` (this run only, not saved).
The overlay is at http://127.0.0.1:6161/ (`/meter` and `/graph` show one panel) for an OBS Browser source. Without a display the program
starts without a window (Qt's `offscreen` platform), so it also runs over SSH or as a service.
The window uses the Fusion style so the menus stay readable on any desktop theme. Dragging uses the window manager's move/resize, so it also works on Wayland.

## Reading rate

`Options` > `Maximum reading rate` caps how often the program asks a UT161E / UT61E+ for a reading (up to 10 per second down to every 2 seconds;
default up to 3 per second). It is an upper limit: the meter and cable answer more slowly than they are asked, so the real rate is lower
(about 7.5 per second at the 10 setting on a UT161E). The window title shows the rate actually reached.
The plain UT61E sends by itself about twice a second, so the setting does nothing for it.

## Cable access

- USB cables (CH9325/HE2325U, CP2110, CH9329) are read through `/dev/hidraw*`. Install `99-ut61e.rules` (instructions inside) so your user may open them, then replug.
- RS232 / USB serial adapters are `/dev/ttyUSB*` or `/dev/ttyACM*`; add yourself to the `dialout` (or `uucp`) group for those.
- The window says "no permission" when the device exists but can't be opened.

## Window

Right-click for the menu (same as the menu bar). Keys: `G` graph, `C` clear graph, `T` always on top, `F11` / double-click hide the title bar
(the window is then see-through if your desktop has a compositor; drag anywhere to move, drag the edges to resize), `Esc` leaves that mode.

## Hardware status

The UT161E is confirmed working on Linux with its included USB cable (CP2110, via hidraw). Everything else (the UT61E, the UT61E+, the other cables)
has only been run against a simulated meter on a pseudo terminal; the window (menus, hiding the title bar) and the overlay pages were checked on X11/XWayland.
The Windows build's UT161E changes (`src/link.h`) are not tested on Windows.
