// Linux reader: serial port (termios) or the UNI-T USB HID cable (hidraw).
// Same behavior as src/link.h; readings and link states go to the callbacks, from the reader thread.
#pragma once
#include <fcntl.h>
#include <glob.h>
#include <linux/hidraw.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include "../decoder.h"

#define APP_VERSION "1.4-linux"

enum LinkState { LINK_OFF, LINK_OPENING, LINK_NOT_FOUND, LINK_BUSY, LINK_DENIED, LINK_WAITING, LINK_UNREADABLE, LINK_OK };

static const char HID_PORT[] = "USB-HID"; // name used in the settings file for the USB cable
static std::atomic<bool> cableLogOn{false};
static std::string cableLogPath;

enum CableType { CH9325, CP2110, CH9329 };
struct HidCable { std::string path; CableType type; };

inline unsigned tickMs() {
    using namespace std::chrono;
    return (unsigned)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

inline std::string readFile(const std::string& f, size_t max = 4096) {
    std::string s;
    if (FILE* p = fopen(f.c_str(), "rb")) {
        char b[1024];
        size_t n;
        while (s.size() < max && (n = fread(b, 1, sizeof b, p)) > 0) s.append(b, n);
        fclose(p);
    }
    return s;
}

// The first usage page of a HID report descriptor (keyboard and mouse interfaces of a CH9329 have 1 and 1)
inline int usagePage(const std::string& hidrawName) {
    const std::string d = readFile("/sys/class/hidraw/" + hidrawName + "/device/report_descriptor");
    for (size_t i = 0; i < d.size();) {
        const unsigned char b = d[i];
        if (b == 0x06 && i + 2 < d.size()) return (unsigned char)d[i + 1] | (unsigned char)d[i + 2] << 8;
        if (b == 0x05 && i + 1 < d.size()) return (unsigned char)d[i + 1];
        i += 1 + ((b & 3) == 3 ? 4 : b & 3);
    }
    return 0;
}

inline std::vector<HidCable> findHidCables() {
    std::vector<HidCable> out;
    glob_t g = {};
    if (glob("/dev/hidraw*", 0, NULL, &g) == 0) {
        for (size_t i = 0; i < g.gl_pathc; i++) {
            const std::string path = g.gl_pathv[i], name = path.substr(5);
            const std::string ue = readFile("/sys/class/hidraw/" + name + "/device/uevent");
            const size_t k = ue.find("HID_ID=");
            unsigned bus, vid, pid;
            if (k == ue.npos || sscanf(ue.c_str() + k, "HID_ID=%x:%x:%x", &bus, &vid, &pid) != 3) continue;
            if ((vid == 0x1a86 && pid == 0xe008) || (vid == 0x04fa && pid == 0x2490)) out.push_back({path, CH9325});
            else if (vid == 0x10c4 && pid == 0xea80) out.push_back({path, CP2110});
            else if (vid == 0x1a86 && pid == 0xe429 && usagePage(name) >= 0xFF00) out.push_back({path, CH9329});
        }
    }
    globfree(&g);
    std::sort(out.begin(), out.end(), [](const HidCable& a, const HidCable& b) { return a.path < b.path; });
    return out;
}

struct ComPort { std::string name, driver; };
inline std::vector<ComPort> listComPorts() {
    std::vector<ComPort> v;
    for (const char* pat : {"/dev/ttyUSB*", "/dev/ttyACM*", "/dev/ttyS*", "/dev/rfcomm*"}) {
        glob_t g = {};
        if (glob(pat, 0, NULL, &g) == 0) {
            for (size_t i = 0; i < g.gl_pathc; i++) {
                const std::string path = g.gl_pathv[i], name = path.substr(5);
                std::string drv;
                char b[256];
                const ssize_t n = readlink(("/sys/class/tty/" + name + "/device/driver").c_str(), b, sizeof b - 1);
                if (n > 0) { b[n] = 0; drv = strrchr(b, '/') ? strrchr(b, '/') + 1 : b; }
                if (!strncmp(name.c_str(), "ttyS", 4) && drv.empty()) continue; // not a real port
                v.push_back({path, drv});
            }
        }
        globfree(&g);
    }
    return v;
}

inline void writeCableLog(const std::string& text) {
    if (cableLogPath.empty()) return;
    if (FILE* f = fopen(cableLogPath.c_str(), "wb")) { fwrite(text.data(), 1, text.size(), f); fclose(f); }
}
inline std::string hexLine(const unsigned char* p, size_t n) {
    static const char d[] = "0123456789ABCDEF";
    std::string s;
    for (size_t i = 0; i < n; i++) { s += d[p[i] >> 4]; s += d[p[i] & 15]; s += ' '; }
    return s + "\n";
}

class Link {
public:
    // Time between requests to a meter that has to be asked (UT161E, UT61E+); the plain UT61E sends at its own pace
    std::atomic<unsigned> pollMs{300};
    std::function<void(int, const Reading&)> onReading;
    std::function<void(int, LinkState)> onState;

private:
    struct State {
        int id; std::string port; int stop;
        State() : stop(eventfd(0, EFD_CLOEXEC)) {}
        ~State() { close(stop); }
        // Waits up to ms; true when asked to stop
        bool stopped(int ms) {
            pollfd p = {stop, POLLIN, 0};
            return poll(&p, 1, ms) > 0;
        }
    };
    std::shared_ptr<State> st;
    int nextId = 0;
    Link(const Link&) = delete;

    void report(State& s, LinkState l) { if (onState) onState(s.id, l); }

    // Tracks what has arrived and tells the window when the meter goes quiet.
    struct Sink {
        Link& L; State& s; es51922::Framer f;
        unsigned last = tickMs(), start = last, lastByte = last;
        LinkState shown = LINK_OPENING;
        std::string info, log; int logged = 0; bool saved = false;
        Sink(Link& l, State& st) : L(l), s(st) {}
        void raw(const unsigned char* p, size_t n) { // keep the first reports for the log
            if (logged >= 200) return;
            logged++;
            log += std::to_string(tickMs() - start) + " ms: " + hexLine(p, n);
        }
        void bytes(const unsigned char* p, size_t n) {
            if (n) lastByte = tickMs();
            for (size_t i = 0; i < n; i++) {
                Reading r;
                if (!f.push(p[i], r)) continue;
                last = tickMs();
                if (shown != LINK_OK) L.report(s, shown = LINK_OK);
                if (L.onReading) L.onReading(s.id, r);
            }
        }
        void tick() {
            const unsigned t = tickMs();
            if (t - last <= 5000) return; // some capacitance readings take seconds
            const LinkState now = t - lastByte < 1500 ? LINK_UNREADABLE : LINK_WAITING;
            if (shown != now) L.report(s, shown = now);
            if (cableLogOn && !saved && t - start > 8000 && !info.empty()) { saved = true; writeCableLog(info + log); }
        }
    };

    static LinkState openError() {
        return errno == EACCES || errno == EPERM ? LINK_DENIED : errno == EBUSY ? LINK_BUSY : LINK_NOT_FOUND;
    }

    LinkState runCom(State& s) {
        const int fd = open(s.port.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) return openError();
        if (ioctl(fd, TIOCEXCL) < 0 || !isatty(fd)) { close(fd); return LINK_BUSY; }
        termios t = {};
        tcgetattr(fd, &t);
        cfmakeraw(&t);
        cfsetispeed(&t, B19200); cfsetospeed(&t, B19200);
        t.c_cflag &= ~(CSIZE | CSTOPB | CRTSCTS);
        t.c_cflag |= CS7 | PARENB | PARODD | CLOCAL | CREAD; // 7O1
        t.c_iflag &= ~(INPCK | IGNPAR | PARMRK | ISTRIP);
        t.c_cc[VMIN] = 0; t.c_cc[VTIME] = 0;
        tcsetattr(fd, TCSANOW, &t);
        int bits = TIOCM_DTR; ioctl(fd, TIOCMBIS, &bits); // the cable is powered from DTR high / RTS low
        bits = TIOCM_RTS; ioctl(fd, TIOCMBIC, &bits);
        tcflush(fd, TCIFLUSH);
        Sink sink(*this, s);
        pollfd p[2] = {{fd, POLLIN, 0}, {s.stop, POLLIN, 0}};
        for (;;) {
            if (poll(p, 2, 100) < 0 && errno != EINTR) break;
            if (p[1].revents) break;
            if (p[0].revents & (POLLERR | POLLHUP | POLLNVAL)) break; // unplugged USB adapter
            if (p[0].revents & POLLIN) {
                unsigned char b[64];
                const ssize_t n = read(fd, b, sizeof b);
                if (n < 0 && errno != EAGAIN && errno != EINTR) break;
                if (n > 0) sink.bytes(b, n);
            }
            sink.tick();
        }
        ioctl(fd, TIOCNXCL);
        close(fd);
        return LINK_NOT_FOUND;
    }

    static bool feature(int fd, const unsigned char* p, size_t n) {
        std::vector<unsigned char> b(p, p + n);
        return ioctl(fd, HIDIOCSFEATURE(n), b.data()) >= 0;
    }
    // Asks a newer-protocol meter (UT61E+, UT161E) for a reading. The plain UT61E sends by itself and ignores this.
    static void pollPlus(int fd, CableType type) {
        const unsigned char q[] = {6, 0xAB, 0xCD, 0x03, 0x5E, 0x01, 0xD9}; // CP2110: the report id is the byte count
        std::vector<unsigned char> b(q, q + sizeof q);
        if (type == CH9329) b.resize(64); // no report id: count, data, padding
        if (write(fd, b.data(), b.size()) < 0) {}
    }

    LinkState runHid(State& s) {
        HidCable c;
        int fd = -1;
        LinkState err = LINK_NOT_FOUND;
        for (auto& k : findHidCables()) {
            fd = open(k.path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
            if (fd >= 0) { c = k; break; }
            err = openError();
        }
        if (fd < 0) return err;

        bool ok = true;
        // The CP2110 is also used by the UT61E+ / UT161E, which talk 9600 baud 8N1 and only answer polls.
        // Start with the UT61E settings and switch to those if nothing readable arrives.
        bool plusSerial = false;
        const unsigned char cfgEs[] = {0x50, 0, 0, 0x4B, 0, 2, 0, 2, 0};   // 19200, odd, no flow, 7 bits, 1 stop
        const unsigned char cfgPlus[] = {0x50, 0, 0, 0x25, 0x80, 0, 0, 3, 0}; // 9600, no parity, no flow, 8 bits, 1 stop
        if (c.type == CP2110) {
            const unsigned char en[] = {0x41, 1};
            ok = feature(fd, en, sizeof en) && feature(fd, cfgEs, sizeof cfgEs);
        } else if (c.type == CH9325) {
            const unsigned char cfg[] = {0, 0x00, 0x4B, 0, 0, 3}; // 19200, 8 bits; the framer drops the parity bit
            ok = feature(fd, cfg, sizeof cfg);
        } // the CH9329 keeps its serial settings in the cable
        if (!ok) { close(fd); return LINK_BUSY; }

        Sink sink(*this, s);
        sink.info = "Uni-T Display " APP_VERSION " cable log\ndevice: " + c.path + "\ntype: " +
                    (c.type == CP2110 ? "CP2110" : c.type == CH9329 ? "CH9329" : "CH9325") + "\nreports:\n";

        pollfd p[2] = {{fd, POLLIN, 0}, {s.stop, POLLIN, 0}};
        unsigned lastPoll = tickMs(), cfgTime = lastPoll;
        bool gotReading = false;
        for (;;) {
            if (poll(p, 2, 50) < 0 && errno != EINTR) break;
            if (p[1].revents) break;
            if (p[0].revents & (POLLERR | POLLHUP | POLLNVAL)) break; // unplugged
            if (p[0].revents & POLLIN) {
                unsigned char r[256];
                const ssize_t n = read(fd, r, sizeof r);
                if (n < 0 && errno != EAGAIN && errno != EINTR) break;
                if (n > 0) {
                    // Windows hands over a leading report id (0 when there are none); keep the same layout
                    std::vector<unsigned char> b;
                    if (c.type != CP2110) b.push_back(0);
                    b.insert(b.end(), r, r + n);
                    const size_t len = b.size();
                    if (c.type != CH9325 || (len > 1 && b[1] != 0xF0)) sink.raw(b.data(), len); // skip empty reports
                    if (c.type == CP2110) { // report id is the byte count
                        if (len > 1 && b[0] >= 1 && b[0] <= 63 && b[0] < len) sink.bytes(&b[1], b[0]);
                    } else if (c.type == CH9329) { // id 0, count, data
                        if (len > 2 && b[1] >= 1 && b[1] <= 63 && b[1] + 2u <= len) sink.bytes(&b[2], b[1]);
                    } else if (len > 2 && (b[1] & 0xF0) == 0xF0) { // id 0, 0xF0 + count, data
                        const size_t k = b[1] & 0x0F;
                        if (k <= 7 && k + 2 <= len) sink.bytes(&b[2], k);
                    }
                }
            }
            const unsigned t = tickMs();
            if (sink.shown == LINK_OK) gotReading = true;
            if (c.type == CP2110 && !gotReading && t - cfgTime > 4000) { // try the other serial settings
                plusSerial = !plusSerial;
                cfgTime = t;
                feature(fd, plusSerial ? cfgPlus : cfgEs, sizeof cfgEs);
            }
            const bool asked = sink.f.plus || (c.type == CP2110 && plusSerial); // a meter known to answer polls
            const unsigned quiet = asked ? 0 : 2500, every = asked ? pollMs.load() : 300;
            if ((c.type == CH9329 || (c.type == CP2110 && plusSerial)) && t - sink.lastByte > quiet && t - lastPoll >= every) {
                lastPoll = t;
                pollPlus(fd, c.type);
            }
            sink.tick();
        }
        close(fd);
        return LINK_NOT_FOUND;
    }

    void run(std::shared_ptr<State> sp) {
        State& s = *sp;
        while (!s.stopped(0)) {
            const LinkState e = s.port == HID_PORT ? runHid(s) : runCom(s);
            if (s.stopped(0)) break;
            report(s, e);
            if (s.stopped(1000)) break; // then try again
        }
    }

public:
    Link() = default;
    ~Link() { shutdown(); }
    int id() const { return st ? st->id : 0; }
    std::string port() const { return st ? st->port : ""; }
    void shutdown() {
        if (st) { uint64_t one = 1; if (write(st->stop, &one, sizeof one) < 0) {} }
        st.reset();
    }
    void connect(const std::string& port) {
        shutdown();
        st = std::make_shared<State>();
        st->id = ++nextId; st->port = port;
        std::thread([this, sp = st] { run(sp); }).detach();
    }
};
