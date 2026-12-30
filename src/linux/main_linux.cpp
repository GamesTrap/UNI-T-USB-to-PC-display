// Uni-T Display for Linux: shows live readings of a UNI-T UT61E / UT161E multimeter for streaming.
// Qt window drawn with QPainter; the OBS overlay is served on http://127.0.0.1:6161/ like in the Windows build.
// Without a display (or with --headless) only the overlay server runs.
#include <QApplication>
#include <QColorDialog>
#include <QDir>
#include <QFontMetricsF>
#include <QImage>
#include <QInputDialog>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>
#include <QStyle>
#include <QStandardPaths>
#include <QTimer>
#include <QWindow>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <clocale>
#include <csignal>
#include <cwctype>
#include <deque>
using std::min; using std::max;
#include "link_linux.h"
#include "web_linux.h"

enum {
    ID_GRAPH = 100, ID_TOPMOST, ID_CLEAN, ID_CLEARGRAPH, ID_TEXTCOLOR, ID_BACKCOLOR, ID_DARK, ID_GREEN,
    ID_REMPOS, ID_AUTOCON, ID_REMGRAPH, ID_DISCONNECT, ID_EXIT, ID_VERSION, ID_LOG, ID_GRAPHCOLOR, ID_DEVICES, ID_WEBPORT,
    ID_SPAN = 200, ID_TRANS = 220, ID_OUTLINE = 240, ID_RATE = 260
};
static const int SPANS[] = {5, 10, 30, 60, 300, 900};
enum { NSPANS = 6 };
static const wchar_t* const SPAN_NAMES[] = {L"5 seconds", L"10 seconds", L"30 seconds", L"1 minute", L"5 minutes", L"15 minutes"};
static const int TRANS[] = {0, 25, 50, 75, 100};
static const char* const TRANS_NAMES[] = {"0% (solid)", "25%", "50%", "75%", "100% (no background)"};
static const char* const OUTLINE_NAMES[] = {"Off", "Thin", "Thick"};
static const unsigned RATES[] = {100, 200, 300, 500, 1000, 2000}; // ms between requests
enum { NRATES = 6 };
static const char* const RATE_NAMES[] = {"Up to 10 per second", "Up to 5 per second", "Up to 3 per second (default)", "Up to 2 per second", "Up to 1 per second", "At most every 2 seconds"};
static const char APP[] = "Uni-T Display";
static const char DEVICES_TEXT[] =
    "Meters\n"
    "  UNI-T UT61E   (ES51922 protocol)\n"
    "  UNI-T UT161E   (newer protocol, as the UT61E+; works on Linux with the included USB cable)\n"
    "  UNI-T UT61E+   (newer protocol)\n"
    "\n"
    "Cables\n"
    "  WCH CH9325 / Hoitek HE2325U   (USB 1a86:e008, 04fa:2490)\n"
    "  Silicon Labs CP2110   (USB 10c4:ea80)\n"
    "  WCH CH9329   (USB 1a86:e429)\n"
    "  RS232 or USB serial adapter   (/dev/ttyUSB*, /dev/ttyACM*)\n";

typedef unsigned Rgb; // 0xRRGGBB
static inline int R(Rgb c) { return c >> 16 & 255; }
static inline int G(Rgb c) { return c >> 8 & 255; }
static inline int B(Rgb c) { return c & 255; }
static inline Rgb rgb(int r, int g, int b) { return (Rgb)(r << 16 | g << 8 | b); }
static inline QColor col(Rgb c, int a = 255) { return QColor(R(c), G(c), B(c), a); }

// ---------- settings ----------
struct Config {
    QString file, dir;
    std::string port;
    bool rememberPos = true, autoConnect = true, rememberGraph = true;
    bool graph = true, topmost = false, clean = false;
    int span = 10, x = 0, y = 0, w = 0, h = 0;
    Rgb text = rgb(120, 255, 180), back = rgb(14, 17, 22), trace = rgb(63, 169, 245);
    int transparency = 50, outline = 1, webPort = 6161;
    unsigned rate = 300;

    int num(QSettings& s, const char* k, int d) { return s.value(k, d).toInt(); }
    Rgb color(QSettings& s, const char* k, Rgb d) {
        const QColor c(s.value(k).toString());
        return c.isValid() ? rgb(c.red(), c.green(), c.blue()) : d;
    }
    static QString hex(Rgb c) { return col(c).name(QColor::HexRgb).toUpper(); }
    void load() {
        dir = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/uni-t-display";
        file = dir + "/Uni-T config.ini";
        cableLogPath = (dir + "/cable-log.txt").toStdString();
        QSettings s(file, QSettings::IniFormat);
        port = s.value("Connection/LastPort").toString().toStdString();
        autoConnect = num(s, "Connection/AutoConnect", 1);
        rememberPos = num(s, "Window/RememberPosition", 1);
        if (rememberPos) { x = num(s, "Window/X", 0); y = num(s, "Window/Y", 0); w = num(s, "Window/Width", 0); h = num(s, "Window/Height", 0); }
        topmost = num(s, "Window/AlwaysOnTop", 0);
        clean = num(s, "Window/HideFrame", 0);
        rememberGraph = num(s, "Graph/RememberState", 1);
        if (rememberGraph) graph = num(s, "Graph/Visible", 1);
        span = num(s, "Graph/TimeSpan", 10);
        if (std::find(std::begin(SPANS), std::end(SPANS), span) == std::end(SPANS)) span = 10;
        text = color(s, "Display/TextColor", text);
        back = color(s, "Display/BackColor", back);
        trace = color(s, "Display/GraphColor", trace);
        transparency = max(0, min(100, num(s, "Display/Transparency", 50)));
        outline = max(0, min(2, num(s, "Display/TextOutline", 1)));
        webPort = num(s, "WEB/Port", num(s, "OBS/Port", 6161)); // [OBS] is the name used before
        rate = num(s, "Connection/ReadingRate", 300);
        if (std::find(std::begin(RATES), std::end(RATES), rate) == std::end(RATES)) rate = 300;
        cableLogOn = num(s, "Log/CableLog", 0) != 0;
    }
    void save() {
        QDir().mkpath(dir);
        QSettings s(file, QSettings::IniFormat);
        s.setValue("Connection/LastPort", QString::fromStdString(port));
        s.setValue("Connection/AutoConnect", (int)autoConnect);
        s.setValue("Window/RememberPosition", (int)rememberPos);
        if (rememberPos && w > 0) { s.setValue("Window/X", x); s.setValue("Window/Y", y); s.setValue("Window/Width", w); s.setValue("Window/Height", h); }
        s.setValue("Window/AlwaysOnTop", (int)topmost);
        s.setValue("Window/HideFrame", (int)clean);
        s.setValue("Graph/RememberState", (int)rememberGraph);
        if (rememberGraph) s.setValue("Graph/Visible", (int)graph);
        s.setValue("Graph/TimeSpan", span);
        s.setValue("Display/TextColor", hex(text));
        s.setValue("Display/BackColor", hex(back));
        s.setValue("Display/GraphColor", hex(trace));
        s.setValue("Display/Transparency", transparency);
        s.setValue("Display/TextOutline", outline);
        s.setValue("WEB/Port", webPort);
        s.remove("OBS"); // drop the old section name
        s.setValue("Connection/ReadingRate", rate);
        s.setValue("Log/CableLog", (int)cableLogOn);
        s.sync();
    }
};

// ---------- state ----------
struct Sample { double t, v; bool valid; int over; };
static Config cfg;
static int webPortNow = 6161; // the port in use: the saved one, or the one given with --web-port for this run
static Link link_;
static WebServer web;
static LinkState state = LINK_OFF;
static Reading cur;
static bool have = false;
static std::deque<Sample> samples;
static class Main* win = nullptr;
static class MeterView* area = nullptr;
static QTimer *frameTimer = nullptr, *scanTimer = nullptr;
static std::atomic<bool> quitRequested{false};

static double now() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}
static Rgb mix(Rgb a, Rgb b, double k) { // solid blend, so chroma keying stays clean
    auto m = [&](int x, int y) { return (int)(x + (y - x) * k); };
    return rgb(m(R(a), R(b)), m(G(a), G(b)), m(B(a), B(b)));
}

// ---------- drawing ----------
typedef QRectF RectF;
typedef QPointF PointF;
enum { NEAR_ = 0, CENTER_ = 1, FAR_ = 2 };
static inline RectF rf(float x, float y, float w, float h) { return RectF(x, y, w, h); }

static float outlineWidth(float px) { return cfg.outline ? max(cfg.outline == 1 ? 1.6f : 3.f, px * (cfg.outline == 1 ? 0.10f : 0.20f)) : 0; }
static Rgb contrast(Rgb c) { // outline color: black around light text, white around dark text
    return R(c) * 3 + G(c) * 6 + B(c) > 1100 ? rgb(0, 0, 0) : rgb(255, 255, 255);
}

// Returns the width of the text.
static float label(QPainter& p, const std::wstring& s, float px, RectF r, int ha, Rgb c, bool bold = true, bool outline = true) {
    if (px < 4 || s.empty()) return 0;
    QFont f;
    f.setFamilies({"Segoe UI", "Noto Sans", "DejaVu Sans", "Sans Serif"});
    f.setPixelSize(max(1, (int)lround(px)));
    f.setBold(bold);
    const QFontMetricsF fm(f);
    const QString t = QString::fromStdWString(s);
    const float w = (float)fm.horizontalAdvance(t), h = (float)fm.height();
    const float x = ha == NEAR_ ? r.x() : ha == FAR_ ? r.x() + r.width() - w : r.x() + (r.width() - w) / 2, y = r.y() + (r.height() - h) / 2;
    const float o = outline ? outlineWidth(px) : 0;
    if (o > 0) {
        QPainterPath path;
        path.addText(x, y + fm.ascent(), f, t);
        p.strokePath(path, QPen(col(contrast(c)), o, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.fillPath(path, col(c));
    } else {
        p.setFont(f);
        p.setPen(col(c));
        p.drawText(QPointF(x, y + fm.ascent()), t);
    }
    return w;
}

static QPainterPath roundRect(RectF r, float d) {
    d = min(d, (float)min(r.width(), r.height()));
    QPainterPath p;
    p.addRoundedRect(r, d / 2, d / 2);
    return p;
}
// Rounded box: see-through background, solid colored border
static void panel(QPainter& p, RectF r, Rgb border, float line) {
    const QPainterPath pa = roundRect(r, min(r.width(), r.height()) * 0.16f);
    if (cfg.transparency < 100) p.fillPath(pa, col(cfg.back, 255 - cfg.transparency * 255 / 100));
    p.strokePath(pa, QPen(col(border), line));
}

// Seven-segment glyph in a cell of w x h. Bits: a b c d e f g = 1 2 4 8 16 32 64
static int segments(wchar_t c) {
    static const int d[] = {63, 6, 91, 79, 102, 109, 125, 7, 127, 111};
    if (c >= L'0' && c <= L'9') return d[c - L'0'];
    return c == L'-' ? 64 : c == L'O' ? 63 : c == L'L' ? 56 : c == L'U' ? 62 : 0;
}
// The caller sets pen (outline pass) or brush (fill pass)
static void glyph(QPainter& p, wchar_t ch, float x, float y, float w, float h) {
    const float t = w * 0.19f, gap = t * 0.10f, k = t / 2, mid = h / 2;
    auto seg = [&](float x1, float y1, float x2, float y2) {
        PointF q[6];
        if (y1 == y2) {
            x1 += gap; x2 -= gap;
            q[0] = {x1, y1}; q[1] = {x1 + k, y1 - k}; q[2] = {x2 - k, y1 - k};
            q[3] = {x2, y1}; q[4] = {x2 - k, y1 + k}; q[5] = {x1 + k, y1 + k};
        } else {
            y1 += gap; y2 -= gap;
            q[0] = {x1, y1}; q[1] = {x1 + k, y1 + k}; q[2] = {x1 + k, y2 - k};
            q[3] = {x1, y2}; q[4] = {x1 - k, y2 - k}; q[5] = {x1 - k, y1 + k};
        }
        for (auto& v : q) v = PointF(v.x() + x + (mid - v.y()) * 0.06f, v.y() + y); // slight slant
        p.drawPolygon(q, 6);
    };
    const int m = segments(ch);
    const float L = k, Rr = w - k, T = k, Bt = h - k;
    if (m & 1) seg(L, T, Rr, T);
    if (m & 2) seg(Rr, T, Rr, mid);
    if (m & 4) seg(Rr, mid, Rr, Bt);
    if (m & 8) seg(L, Bt, Rr, Bt);
    if (m & 16) seg(L, mid, L, Bt);
    if (m & 32) seg(L, T, L, mid);
    if (m & 64) seg(L, mid, Rr, mid);
}

static std::wstring statusText() {
    const std::string port = link_.port();
    const std::wstring p = port == HID_PORT ? L"USB cable" : QString::fromStdString(port).toStdWString();
    switch (state) {
        case LINK_OPENING: return L"Connecting to " + p + L"...";
        case LINK_NOT_FOUND: return p + L" not found, retrying...";
        case LINK_BUSY: return p + L" is in use by another program";
        case LINK_DENIED: return p + L": no permission (see README-linux.md)";
        case LINK_WAITING: return L"No data on " + p + L". Is the meter on?";
        case LINK_UNREADABLE: return cableLogOn ? L"Cable data not readable, see cable-log.txt" : L"Cable data not readable (Help menu: log)";
        case LINK_OK: return L"";
        default: return cfg.port.empty() ? L"Plug in the USB cable or right-click to pick a port" : L"Disconnected";
    }
}

static void drawReading(QPainter& p, RectF r) {
    const float topH = min((float)r.height() * 0.24f, (float)r.width() * 0.11f);
    const Rgb dim = mix(cfg.back, cfg.text, 0.6);
    const bool live = have && state == LINK_OK;

    // Top row: mode on the left, flags on the right
    std::wstring flags;
    auto add = [&](bool on, const wchar_t* s) { if (on) flags += (flags.empty() ? L"" : L"  ") + std::wstring(s); };
    if (live) {
        add(cur.lowBattery, L"LOW BATT");
        add(cur.hold, L"HOLD"); add(cur.rel, L"REL");
        add(cur.maxHold || cur.peakMax, L"MAX"); add(cur.minHold || cur.peakMin, L"MIN");
        add(cur.lpf, L"LPF");
        const bool ranged = cur.mode != L"DIODE" && cur.mode != L"CONTINUITY" && cur.mode != L"DUTY CYCLE";
        if (ranged) add(true, cur.autoRange ? L"AUTO" : L"MANUAL");
    }
    const float px = topH * 0.62f;
    label(p, live ? cur.mode : statusText(), live ? px : px * 0.68f, rf(r.x(), r.y(), r.width(), topH), NEAR_, cfg.text);
    label(p, flags, px * 0.58f, rf(r.x(), r.y(), r.width(), topH), FAR_, dim);

    // Digits: sign + 5 cells + decimal point, always the same size so nothing jumps
    const RectF a(r.x(), r.y() + topH, r.width(), r.height() - topH);
    float h = a.height() * 0.86f, w = h * 0.54f, pitch = w * 1.24f;
    const float need = pitch * 5 + w * 0.62f + w * 0.2f + w * 1.9f; // digits, sign, point, unit
    if (need > a.width()) { float k = a.width() / need; h *= k; w *= k; pitch *= k; }
    const float unitW = w * 1.9f, y = a.y() + (a.height() - h) / 2;
    const float total = pitch * 5 + w * 0.82f + unitW;
    float x = a.x() + (a.width() + total) / 2 - unitW; // right edge of the digits
    std::wstring s = live ? cur.text : L"-----";
    const Rgb ink = live ? cfg.text : mix(cfg.back, cfg.text, 0.35);
    const bool neg = live && s[0] == L'-';
    if (neg) s.erase(0, 1);
    const float dot = w * 0.21f, right = x;
    auto digits = [&] {
        x = right;
        for (int i = (int)s.size() - 1; i >= 0; i--) {
            if (s[i] == L'.') { // the point sits in the gap between two digits
                p.drawEllipse(rf(x + (pitch - w) / 2 - dot * 0.72f - h * 0.03f, y + h - dot, dot, dot));
                continue;
            }
            x -= pitch;
            glyph(p, s[i], x + (pitch - w) / 2, y, w, h);
        }
        if (neg) glyph(p, L'-', x - w * 0.55f, y, w * 0.6f, h);
    };
    if (cfg.outline) { // all outlines first, so none covers a neighboring segment
        p.setPen(QPen(col(contrast(cfg.text)), max(2.f, w * (cfg.outline == 1 ? 0.10f : 0.18f)), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        digits();
    }
    p.setPen(Qt::NoPen);
    p.setBrush(col(ink));
    digits();
    p.setBrush(Qt::NoBrush);
    if (live)
        label(p, cur.unit, h * 0.40f, rf(a.x() + (a.width() + total) / 2 - unitW, y + h * 0.42f, unitW * 1.2f, h * 0.62f), NEAR_, cfg.text);
}

static std::wstring si(double v, double step, const std::wstring& unit) {
    struct P { double m; const wchar_t* s; };
    static const P ps[] = {{1e6, L"M"}, {1e3, L"k"}, {1, L""}, {1e-3, L"m"}, {1e-6, L"\u00B5"}, {1e-9, L"n"}, {1e-12, L"p"}};
    P pp = ps[2];
    double a = fabs(v) < step / 2 ? 0 : fabs(v);
    if (!a) v = 0;
    else if (unit != L"%") for (auto& q : ps) { pp = q; if (a >= q.m * 0.9999) break; }
    int dec = max(0, min(6, (int)ceil(-log10(step / pp.m) - 1e-6)));
    if (!a) dec = 0;
    wchar_t b[64];
    swprintf(b, 64, L"%.*f ", dec, v / pp.m);
    return b + std::wstring(a ? pp.s : L"") + unit;
}

struct GraphView {
    RectF all, plot;          // the panel's inside, and the area of the line
    float px = 0, axisW = 0;
    double lo = 0, hi = 0;
    bool any = false, over = false, under = false;
    float edge() const { return max(3.f, (float)plot.height() * 0.05f); } // distance of the OL line from the border
    float y(double v) const { return plot.y() + (float)((hi - v) / (hi - lo)) * plot.height(); }
    float top() const { return plot.y() + edge(); }
    float bottom() const { return plot.y() + plot.height() - edge(); }
    bool usable() const { return plot.width() >= 20 && plot.height() >= 15; }
};

// Where a sample goes: 0 on the scale, 1 / -1 at the top / bottom edge (OL / UL), 2 left out.
// A lone OL is what the meter sends while it changes range, so the line runs straight past it.
static int place(size_t i) {
    const int o = samples[i].over;
    if (!o) return samples[i].valid ? 0 : 2;
    if ((i && samples[i - 1].over == o) || (i + 1 < samples.size() && samples[i + 1].over == o)) return o;
    return 2;
}

static GraphView graphView(RectF r) {
    GraphView gv;
    gv.all = r;
    const float px = gv.px = max(12.f, min((float)r.height() * 0.10f, (float)r.width() * 0.030f));
    gv.axisW = px * 5.4f;
    gv.plot = rf(r.x(), r.y() + px * 2.0f, r.width() - gv.axisW, r.height() - px * 2.0f);
    const double t0 = now() - cfg.span;
    double lo = 0, hi = 0;
    for (size_t i = 0; i < samples.size(); i++) {
        if (i + 1 < samples.size() && samples[i + 1].t < t0) continue; // fully off screen
        const int at = place(i);
        if (at) { gv.over |= at == 1; gv.under |= at == -1; continue; }
        double v = samples[i].v;
        if (!gv.any) { lo = hi = v; gv.any = true; }
        lo = min(lo, v); hi = max(hi, v);
    }
    // Keep a sensible minimum height so last-digit noise does not fill the graph
    double span = max(hi - lo, max(fabs(hi), fabs(lo)) * 0.002);
    if (span <= 0) span = cur.baseUnit == L"F" ? 1e-9 : 1e-3;
    const double c = (lo + hi) / 2;
    gv.lo = c - span * (gv.under ? 0.85 : 0.6); // leave room for the OL / UL line
    gv.hi = c + span * (gv.over ? 0.85 : 0.6);
    return gv;
}

static void drawAxes(QPainter& p, const GraphView& gv) {
    const RectF r = gv.all, pl = gv.plot;
    const float px = gv.px;
    const bool live = have && state == LINK_OK;
    const Rgb white = contrast(cfg.back) == rgb(0, 0, 0) ? rgb(20, 24, 30) : rgb(235, 240, 246), dim = mix(cfg.back, white, cfg.outline ? 0.88 : 0.7);
    const bool small = cfg.outline != 0; // thin letters drown in their outline

    // Title and unit at the top left, time span at the top right
    const RectF head = rf(r.x(), r.y(), r.width(), px * 1.7f);
    std::wstring title = have || !samples.empty() ? cur.mode : L"GRAPH";
    for (auto& ch : title) ch = (wchar_t)std::towlower(ch);
    title[0] = (wchar_t)std::towupper(title[0]);
    if (title.size() > 3 && title[2] == L' ') title[1] = (wchar_t)std::towupper(title[1]), title[3] = (wchar_t)std::towupper(title[3]); // "DC Voltage"
    const float tw = label(p, title, px * 1.25f, head, NEAR_, white, false);
    if (!cur.baseUnit.empty())
        label(p, cur.baseUnit, px * 1.1f, rf(r.x() + tw + px * 0.5f, head.y(), r.width(), head.height()), NEAR_, dim, small);
    const int n = (int)(std::find(std::begin(SPANS), std::end(SPANS), cfg.span) - std::begin(SPANS));
    label(p, SPAN_NAMES[n], px, head, FAR_, dim, small);
    if (!gv.usable()) return;

    // Box with the value scale on its right side
    const RectF box = rf(pl.x(), pl.y(), r.x() + r.width() - pl.x(), pl.height());
    float tagY = -1000;
    std::wstring tag;
    if (live) {
        tag = cur.over ? cur.text : cur.text + L" " + cur.unit;
        if (cur.over) tagY = cur.over > 0 ? gv.top() : gv.bottom();
        else if (!samples.empty() && samples.back().valid) tagY = gv.y(samples.back().v);
    }
    const float tx = pl.x() + pl.width(), th = px * 1.6f;
    if (tagY > -1000) tagY = max((float)pl.y() + th / 2 + 1, min((float)pl.y() + (float)pl.height() - th / 2 - 1, tagY)); // keep the tag inside the box
    if (gv.any) {
        const double lo = gv.lo, hi = gv.hi;
        const double want = (hi - lo) / max(2.f, min(6.f, (float)pl.height() / (px * 2.2f)));
        const double mag = pow(10, floor(log10(want)));
        const double step = mag * (want / mag <= 1 ? 1 : want / mag <= 2 ? 2 : want / mag <= 5 ? 5 : 10);
        for (double v = ceil(lo / step) * step; v <= hi; v += step) {
            const float y = gv.y(v);
            if (y < pl.y() + px * 0.8f || y > pl.y() + pl.height() - px * 0.8f) continue;
            if ((gv.over && y < gv.top() + px * 1.2f) || (gv.under && y > gv.bottom() - px * 1.2f)) continue;
            p.setPen(QPen(col(white, 45), 1));
            p.drawLine(QPointF(pl.x() + 1, y), QPointF(tx, y));
            if (fabs(y - tagY) < px * 1.8f) continue;
            label(p, si(v, step, cur.baseUnit), px, rf(tx + px * 0.4f, y - px, gv.axisW, px * 2), NEAR_, dim, small);
        }
    }
    auto edgeLabel = [&](const wchar_t* s, float y) {
        if (fabs(y - tagY) >= px * 1.8f)
            label(p, s, px, rf(tx + px * 0.4f, y - px, gv.axisW, px * 2), NEAR_, dim, small);
    };
    if (gv.over) edgeLabel(L"OL", gv.top());
    if (gv.under) edgeLabel(cur.baseUnit == L"Hz" ? L"UL" : L"-OL", gv.bottom());
    p.setPen(QPen(col(cfg.trace, 110), 1));
    p.drawLine(QPointF(tx, pl.y()), QPointF(tx, pl.y() + pl.height()));
    p.strokePath(roundRect(box, min(box.width(), box.height()) * 0.14f), QPen(col(cfg.trace, 150), 1));
    if (tagY > -1000) { // the current value
        const RectF t = rf(tx, tagY - th / 2, gv.axisW, th);
        p.fillPath(roundRect(t, th * 0.35f), col(cfg.trace));
        const float tpx = min(px, gv.axisW / max((size_t)1, tag.size()) * 1.55f);
        label(p, tag, tpx, rf(tx, t.y(), t.width(), th), CENTER_, contrast(cfg.trace), true, false);
    }
}

static void drawLine(QPainter& p, const GraphView& gv) {
    if (!gv.usable()) return;
    const RectF pl = gv.plot;
    const double t0 = now() - cfg.span;
    p.save();
    // follows the rounded corners of the box
    p.setClipPath(roundRect(rf(pl.x(), pl.y(), gv.all.x() + gv.all.width() - pl.x(), pl.height()), min(gv.all.width(), pl.height()) * 0.14f));
    p.setClipRect(pl, Qt::IntersectClip);
    const float line = max(2.f, (float)gv.all.height() * 0.013f);
    QPolygonF pts;
    auto flush = [&] {
        if (pts.size() > 1) {
            QPolygonF area(pts);
            area << PointF(pts.back().x(), pl.y() + pl.height()) << PointF(pts.front().x(), pl.y() + pl.height());
            p.setPen(Qt::NoPen);
            p.setBrush(col(cfg.trace, 45));
            p.drawPolygon(area);
            p.setBrush(Qt::NoBrush);
            if (cfg.outline) {
                p.setPen(QPen(col(contrast(cfg.trace)), line + (cfg.outline == 1 ? 2.f : 4.f), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                p.drawPolyline(pts);
            }
            p.setPen(QPen(col(cfg.trace), line, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.drawPolyline(pts);
        }
        pts.clear();
    };
    for (size_t i = 0; i < samples.size(); i++) {
        if (i + 1 < samples.size() && samples[i + 1].t < t0) continue;
        if (i && samples[i].t - samples[i - 1].t > 5.5) flush(); // the cable or meter was off
        const int o = place(i);
        if (o == 2) continue;
        pts << PointF(pl.x() + (float)((samples[i].t - t0) / cfg.span) * pl.width(),
                      o > 0 ? gv.top() : o < 0 ? gv.bottom() : gv.y(samples[i].v));
    }
    // Hold the newest value up to "now" so the line moves on every frame
    if (!pts.isEmpty() && state == LINK_OK) pts << PointF(pl.x() + pl.width(), pts.back().y());
    flush();
    p.restore();
}

// ---------- canvases ----------
static unsigned version = 1; // goes up when text, digits, axes or settings change

// One place the overlay is shown: the window, or one of the pages for OBS.
struct Canvas {
    QImage still, frame;     // everything but the line; the finished picture (premultiplied ARGB)
    GraphView shown;
    unsigned drawn = 0;
    int drawnBackdrop = -1;
    // backdrop: 0 transparent, 1 checkerboard (stands for "see-through" in a normal window)
    void render(int w, int h, int view, int backdrop) {
        if (still.width() != w || still.height() != h) {
            still = QImage(w, h, QImage::Format_ARGB32_Premultiplied);
            drawn = 0;
        }
        const float line = max(1.5f, min(w, h) * 0.005f), o = line / 2 + 1, gap = max(4.f, min(w, h) * 0.02f);
        const RectF all = rf(o, o, w - 2 * o, h - 2 * o);
        RectF mp = all, gp = all;
        if (view == VIEW_BOTH) {
            mp.setHeight(min((float)all.height() * 0.50f, (float)all.width() * 0.44f));
            gp.setTop(gp.top() + mp.height() + gap);
        }
        auto inside = [](RectF r) { const float m = max(5.f, min((float)r.width(), (float)r.height()) * 0.06f); return rf(r.x() + m * 1.3f, r.y() + m, r.width() - 2.6f * m, r.height() - 2 * m); };
        GraphView gv;
        bool stale = drawn != version || drawnBackdrop != backdrop;
        if (view & VIEW_GRAPH) {
            gv = graphView(inside(gp));
            if (gv.lo != shown.lo || gv.hi != shown.hi || gv.any != shown.any || gv.over != shown.over || gv.under != shown.under) stale = true;
            shown = gv;
        }
        if (stale) {
            still.fill(cfg.transparency ? QColor(0, 0, 0, 0) : col(cfg.back));
            QPainter p(&still);
            p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
            if (backdrop && cfg.transparency)
                for (int y = 0; y < h; y += 8)
                    for (int x = 0; x < w; x += 8)
                        p.fillRect(x, y, 8, 8, ((x / 8) + (y / 8)) & 1 ? QColor(92, 96, 102) : QColor(70, 74, 80));
            if (view & VIEW_METER) { panel(p, mp, cfg.text, line); drawReading(p, inside(mp)); }
            if (view & VIEW_GRAPH) { panel(p, gp, cfg.trace, line); drawAxes(p, gv); }
            drawn = version; drawnBackdrop = backdrop;
        }
        frame = still; // painting on it makes a private copy
        if (view & VIEW_GRAPH) {
            QPainter p(&frame);
            p.setRenderHints(QPainter::Antialiasing);
            drawLine(p, gv);
        }
    }
};
static Canvas winCanvas, webCanvas[4];

static void renderJob(RenderJob& j) {
    int view = j.view;
    if (view == VIEW_BOTH && !cfg.graph) view = VIEW_METER;
    const bool moving = (view & VIEW_GRAPH) && state == LINK_OK;
    j.version = version;
    if (!moving && j.have == version) return;
    Canvas& c = webCanvas[j.view];
    if (!c.frame.isNull() && view != j.view) c.drawn = 0; // graph was switched off for this page
    c.render(j.w, j.h, view, 0);
    const QImage img = c.frame.convertToFormat(QImage::Format_RGBA8888); // straight (not premultiplied) alpha for the canvas
    j.rgba.resize((size_t)j.w * j.h * 4);
    for (int y = 0; y < j.h; y++) memcpy(&j.rgba[(size_t)y * j.w * 4], img.constScanLine(y), (size_t)j.w * 4);
    j.changed = true;
}
// The web connection threads ask the main thread to render, because fonts and painters are used there
static void renderOnMain(RenderJob& j) {
    QMetaObject::invokeMethod(qApp, [&j] { renderJob(j); }, Qt::BlockingQueuedConnection);
}

// ---------- actions ----------
static void showFrame();
static void redraw() { version++; showFrame(); }
static void updateTimer() {
    // ~60 frames per second while the graph moves, otherwise only redraw on new readings
    if (!frameTimer) return;
    if (cfg.graph && state == LINK_OK) { if (!frameTimer->isActive()) frameTimer->start(15); }
    else frameTimer->stop();
}
static void setTitle(const QString& t);
static void setState(LinkState s) {
    state = s;
    if (s != LINK_OK) { have = false; setTitle(APP); }
    updateTimer();
    redraw();
}
static void connectTo(const std::string& port) {
    if (port != cfg.port) { cfg.port = port; cfg.save(); }
    samples.clear();
    link_.connect(port);
    setState(LINK_OPENING);
}

static void command(int id);

class MeterView : public QWidget {
    bool down = false, resize = false;
    QPoint start;
    Qt::Edges edge;
    Qt::Edges edgesAt(QPoint p) const {
        const int e = 8;
        Qt::Edges r;
        if (!cfg.clean) return r;
        if (p.x() < e) r |= Qt::LeftEdge;
        if (p.x() >= width() - e) r |= Qt::RightEdge;
        if (p.y() < e) r |= Qt::TopEdge;
        if (p.y() >= height() - e) r |= Qt::BottomEdge;
        return r;
    }
public:
    QMenu* popup = nullptr;
    MeterView() { setMinimumSize(200, 100); setMouseTracking(false); }
protected:
    void paintEvent(QPaintEvent*) override {
        if (width() <= 0 || height() <= 0) return;
        winCanvas.render(width(), height(), cfg.graph ? VIEW_BOTH : VIEW_METER, cfg.clean ? 0 : 1);
        QPainter p(this);
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.drawImage(0, 0, winCanvas.frame);
    }
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::RightButton) { popup->popup(e->globalPosition().toPoint()); return; }
        if (e->button() != Qt::LeftButton) return;
        down = true; start = e->globalPosition().toPoint();
        edge = edgesAt(e->position().toPoint());
        resize = edge != Qt::Edges();
    }
    void mouseReleaseEvent(QMouseEvent*) override { down = false; }
    void mouseMoveEvent(QMouseEvent* e) override { // drag the window from anywhere
        if (!down || (e->globalPosition().toPoint() - start).manhattanLength() < 4) return;
        down = false;
        if (QWindow* w = window()->windowHandle()) { if (resize) w->startSystemResize(edge); else w->startSystemMove(); }
    }
    void mouseDoubleClickEvent(QMouseEvent* e) override { if (e->button() == Qt::LeftButton) { down = false; command(ID_CLEAN); } }
};

class Main : public QMainWindow {
public:
    void capturePos() {
        if (!isVisible() || isMaximized() || isFullScreen()) return;
        cfg.x = x(); cfg.y = y(); cfg.w = width(); cfg.h = height();
    }
    void applyFlags() {
        Qt::WindowFlags f = Qt::Window;
        if (cfg.clean) f |= Qt::FramelessWindowHint;
        if (cfg.topmost) f |= Qt::WindowStaysOnTopHint;
        const QPoint pos = this->pos();
        setWindowFlags(f);
        setAttribute(Qt::WA_TranslucentBackground, cfg.clean); // see-through when the title bar is hidden (needs a compositor)
        menuBar()->setVisible(!cfg.clean);
        move(pos);
        show();
    }
protected:
    void moveEvent(QMoveEvent*) override { capturePos(); }
    void resizeEvent(QResizeEvent*) override { capturePos(); }
    void closeEvent(QCloseEvent*) override { capturePos(); cfg.save(); qApp->quit(); }
    void keyPressEvent(QKeyEvent* e) override {
        if (e->modifiers() & (Qt::ControlModifier | Qt::AltModifier)) { QMainWindow::keyPressEvent(e); return; }
        switch (e->key()) {
            case Qt::Key_G: command(ID_GRAPH); break;
            case Qt::Key_T: command(ID_TOPMOST); break;
            case Qt::Key_C: command(ID_CLEARGRAPH); break;
            case Qt::Key_F11: command(ID_CLEAN); break;
            case Qt::Key_Escape: if (cfg.clean) command(ID_CLEAN); break;
            default: QMainWindow::keyPressEvent(e);
        }
    }
};

static void showFrame() { if (area) area->update(); } // the line moved; repaint soon
static void setTitle(const QString& t) { if (win) win->setWindowTitle(t); }

static bool pickColor(Rgb& c) {
    const QColor n = QColorDialog::getColor(col(c), win, "Pick a color");
    if (!n.isValid()) return false;
    c = rgb(n.red(), n.green(), n.blue());
    return true;
}

static void changeWebPort() {
    bool ok = false;
    const int port = QInputDialog::getInt(win, "Web port", "Port of the page for the OBS Browser source:", webPortNow, 1024, 65535, 1, &ok);
    if (!ok || (port == webPortNow && web.port)) return;
    const int old = webPortNow;
    web.stop();
    if (!web.start(port, renderOnMain)) {
        web.start(old, renderOnMain);
        QMessageBox::warning(win, APP, QString("Port %1 is in use by another program.").arg(port));
        return;
    }
    webPortNow = cfg.webPort = port;
    cfg.save();
}

static void command(int id) {
    if (id >= ID_TRANS && id < ID_TRANS + 5) cfg.transparency = TRANS[id - ID_TRANS];
    else if (id >= ID_OUTLINE && id < ID_OUTLINE + 3) cfg.outline = id - ID_OUTLINE;
    else if (id >= ID_RATE && id < ID_RATE + NRATES) link_.pollMs = cfg.rate = RATES[id - ID_RATE];
    else if (id >= ID_SPAN && id < ID_SPAN + NSPANS) cfg.span = SPANS[id - ID_SPAN];
    else switch (id) {
        case ID_GRAPH: cfg.graph = !cfg.graph; updateTimer(); break;
        case ID_CLEARGRAPH: samples.clear(); break;
        case ID_TOPMOST: cfg.topmost = !cfg.topmost; if (win) win->applyFlags(); break;
        case ID_CLEAN: cfg.clean = !cfg.clean; if (win) win->applyFlags(); break;
        case ID_TEXTCOLOR: if (!pickColor(cfg.text)) return; break;
        case ID_BACKCOLOR: if (!pickColor(cfg.back)) return; break;
        case ID_GRAPHCOLOR: if (!pickColor(cfg.trace)) return; break;
        case ID_DARK: cfg.text = rgb(120, 255, 180); cfg.back = rgb(14, 17, 22); cfg.trace = rgb(63, 169, 245); break;
        case ID_GREEN: cfg.text = rgb(255, 255, 255); cfg.back = rgb(0, 255, 0); cfg.transparency = 0; break; // for a chroma key
        case ID_LOG: cableLogOn = !cableLogOn; break;
        case ID_REMPOS: cfg.rememberPos = !cfg.rememberPos; break;
        case ID_AUTOCON: cfg.autoConnect = !cfg.autoConnect; break;
        case ID_REMGRAPH: cfg.rememberGraph = !cfg.rememberGraph; break;
        case ID_DISCONNECT: link_.shutdown(); setState(LINK_OFF); return;
        case ID_EXIT: if (win) win->capturePos(); cfg.save(); qApp->quit(); return;
        case ID_WEBPORT: changeWebPort(); return;
        case ID_DEVICES: {
            QMessageBox box(QMessageBox::Information, "Supported Uni-T devices", DEVICES_TEXT, QMessageBox::Ok, win);
            box.setTextFormat(Qt::PlainText);
            box.exec();
            return;
        }
        case ID_VERSION:
            QMessageBox::information(win, APP, QString("Uni-T Display, version %1\nOBS overlay: http://127.0.0.1:%2/").arg(APP_VERSION).arg(webPortNow));
            return;
        default: return;
    }
    if (win) win->capturePos();
    cfg.save();
    redraw();
}

// ---------- menus ----------
struct Act { int id; QAction* a; };
static std::vector<Act> acts;
static QMenu* portMenu;

static QAction* addAct(QMenu* m, const QString& text, int id, bool check = false) {
    QAction* a = m->addAction(text);
    a->setCheckable(check);
    QObject::connect(a, &QAction::triggered, [id] { command(id); });
    acts.push_back({id, a});
    return a;
}
static void refreshMenu() {
    portMenu->clear();
    const std::string active = link_.port();
    auto add = [&](const std::string& id, const QString& text) {
        QAction* a = portMenu->addAction(text);
        a->setCheckable(true);
        a->setChecked(id == active);
        QObject::connect(a, &QAction::triggered, [id] { connectTo(id); });
    };
    add(HID_PORT, !findHidCables().empty() ? "UNI-T USB cable" : "UNI-T USB cable (not detected)");
    for (auto& p : listComPorts()) add(p.name, QString::fromStdString(p.name + (p.driver.empty() ? "" : "  (" + p.driver + ")")));
    portMenu->addSeparator();
    addAct(portMenu, "&Disconnect", ID_DISCONNECT)->setEnabled(!active.empty());
    addAct(portMenu, "E&xit", ID_EXIT);
    acts.erase(std::remove_if(acts.begin(), acts.end(), [](const Act& a) { return a.id == ID_DISCONNECT || a.id == ID_EXIT; }), acts.end());
    auto check = [](int id, bool on) { for (auto& a : acts) if (a.id == id) a.a->setChecked(on); };
    check(ID_GRAPH, cfg.graph); check(ID_TOPMOST, cfg.topmost); check(ID_CLEAN, cfg.clean);
    check(ID_REMPOS, cfg.rememberPos); check(ID_LOG, cableLogOn); check(ID_AUTOCON, cfg.autoConnect); check(ID_REMGRAPH, cfg.rememberGraph);
    for (int i = 0; i < 5; i++) check(ID_TRANS + i, cfg.transparency == TRANS[i]);
    for (int i = 0; i < 3; i++) check(ID_OUTLINE + i, cfg.outline == i);
    for (int i = 0; i < NRATES; i++) check(ID_RATE + i, cfg.rate == RATES[i]);
    for (int i = 0; i < NSPANS; i++) check(ID_SPAN + i, cfg.span == SPANS[i]);
}

// The same four menus are in the menu bar and the right-click menu
static void buildMenus(Main* w, MeterView* d) {
    QMenu* conn = new QMenu("&Connection", w);
    QMenu* view = new QMenu("&View", w);
    QMenu* opt = new QMenu("&Options", w);
    QMenu* help = new QMenu("&Help", w);
    portMenu = conn;
    QMenu* span = new QMenu("Graph time &span", view);
    QMenu* trans = new QMenu("Background trans&parency", view);
    QMenu* outl = new QMenu("Text &outline", view);
    for (int i = 0; i < NSPANS; i++) addAct(span, QString::fromStdWString(SPAN_NAMES[i]), ID_SPAN + i, true);
    for (int i = 0; i < 5; i++) addAct(trans, TRANS_NAMES[i], ID_TRANS + i, true);
    for (int i = 0; i < 3; i++) addAct(outl, OUTLINE_NAMES[i], ID_OUTLINE + i, true);
    addAct(view, "Show &graph\tG", ID_GRAPH, true);
    view->addMenu(span);
    addAct(view, "&Clear graph\tC", ID_CLEARGRAPH);
    view->addSeparator();
    addAct(view, "&Hide title bar and menu\tF11", ID_CLEAN, true);
    addAct(view, "Always on &top\tT", ID_TOPMOST, true);
    view->addSeparator();
    view->addMenu(trans);
    view->addMenu(outl);
    addAct(view, "Te&xt color...", ID_TEXTCOLOR);
    addAct(view, "&Background color...", ID_BACKCOLOR);
    addAct(view, "G&raph color...", ID_GRAPHCOLOR);
    addAct(view, "&Dark colors", ID_DARK);
    addAct(view, "Gr&een screen colors", ID_GREEN);
    QMenu* rate = new QMenu("&Maximum reading rate", opt);
    for (int i = 0; i < NRATES; i++) addAct(rate, RATE_NAMES[i], ID_RATE + i, true);
    opt->addMenu(rate);
    opt->addSeparator();
    addAct(opt, "Remember window &position", ID_REMPOS, true);
    addAct(opt, "&Auto-connect to last port", ID_AUTOCON, true);
    addAct(opt, "Remember &graph on/off", ID_REMGRAPH, true);
    opt->addSeparator();
    addAct(opt, "&Web port...", ID_WEBPORT);
    addAct(help, "Uni-T Display, version " APP_VERSION, ID_VERSION);
    addAct(help, "&Supported Uni-T devices...", ID_DEVICES);
    help->addSeparator();
    addAct(help, "Write cable-log.txt when the cable has &problems", ID_LOG, true);
    for (QMenu* m : {conn, view, opt, help}) {
        w->menuBar()->addMenu(m);
        QObject::connect(m, &QMenu::aboutToShow, refreshMenu);
    }
    QMenu* pop = new QMenu(d);
    for (QMenu* m : {conn, view, opt, help}) pop->addMenu(m);
    d->popup = pop;
    refreshMenu();
}

// ---------- readings ----------
// The title bar shows how often the meter really sends, averaged over the last few readings
static void showRate() {
    const size_t n = min(samples.size(), (size_t)9);
    static double last = 0;
    if (!win || n < 4 || now() - last < 1) return;
    last = now();
    const double dt = samples.back().t - samples[samples.size() - n].t;
    if (dt <= 0) return;
    setTitle(QString("%1 - %2 readings/s").arg(APP).arg((n - 1) / dt, 0, 'f', 1));
}

static void onReading(const Reading& r) {
    // The graph restarts when the quantity changes, but not when only the range does
    if (have && (r.mode != cur.mode || r.baseUnit != cur.baseUnit)) samples.clear();
    else if (!have && !samples.empty() && r.mode != cur.mode) samples.clear();
    const bool freeze = have && r.hold && cur.hold && r.mode == cur.mode; // the meter keeps sending live values in HOLD
    samples.push_back({now(), r.value, r.valid, r.over});
    showRate();
    while (samples.size() > 2 && samples[1].t < samples.back().t - SPANS[NSPANS - 1]) samples.pop_front();
    if (!freeze) cur = r;
    have = true;
    redraw();
}

static void scanForCable() { // first run: connect as soon as the USB cable shows up
    if (!link_.port().empty()) { scanTimer->stop(); return; }
    if (!findHidCables().empty()) { scanTimer->stop(); connectTo(HID_PORT); }
}

int main(int argc, char** argv) {
    bool headless = false;
    std::string connect;
    int cliWebPort = 0;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--headless") headless = true;
        else if (a == "--connect" && i + 1 < argc) connect = argv[++i];
        else if (a == "--web-port" && i + 1 < argc) {
            cliWebPort = atoi(argv[++i]);
            if (cliWebPort < 1024 || cliWebPort > 65535) { fprintf(stderr, "--web-port needs a number from 1024 to 65535\n"); return 1; }
        }
        else {
            printf("Uni-T Display %s\n  --headless        no window, only the OBS overlay server\n"
                   "  --connect PORT    connect to PORT (a device such as /dev/ttyUSB0, or %s) instead of the saved one\n"
                   "  --web-port N      serve the OBS overlay on port N (1024-65535) for this run; default is the saved port, 6161\n",
                   APP_VERSION, HID_PORT);
            return a == "--help" || a == "-h" ? 0 : 1;
        }
    }
    const bool noDisplay = !getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY");
    if (headless || noDisplay) qputenv("QT_QPA_PLATFORM", "offscreen"); // the program still needs fonts and painters
    if (!headless && noDisplay) fprintf(stderr, "No display available, running without a window.\n");
    QApplication app(argc, argv);
    setlocale(LC_NUMERIC, "C"); // axis numbers always with a decimal point
    QApplication::setApplicationName(APP);
    app.setStyle("Fusion"); // menus stay readable whatever the desktop theme gives
    app.setPalette(app.style()->standardPalette());
    cfg.load();
    link_.pollMs = cfg.rate;
    webPortNow = cliWebPort ? cliWebPort : cfg.webPort;

    signal(SIGINT, [](int) { quitRequested = true; });
    signal(SIGTERM, [](int) { quitRequested = true; });
    QTimer quitTimer;
    QObject::connect(&quitTimer, &QTimer::timeout, [] { if (quitRequested) qApp->quit(); });
    quitTimer.start(200);

    link_.onReading = [](int id, const Reading& r) {
        QMetaObject::invokeMethod(qApp, [id, r] { if (id == link_.id()) onReading(r); }, Qt::QueuedConnection);
    };
    link_.onState = [](int id, LinkState s) {
        QMetaObject::invokeMethod(qApp, [id, s] { if (id == link_.id()) setState(s); }, Qt::QueuedConnection);
    };

    frameTimer = new QTimer(&app);
    QObject::connect(frameTimer, &QTimer::timeout, showFrame);
    scanTimer = new QTimer(&app);
    QObject::connect(scanTimer, &QTimer::timeout, scanForCable);

    if (!headless && !noDisplay) {
        win = new Main;
        area = new MeterView;
        win->setWindowTitle(APP);
        win->setCentralWidget(area);
        win->setMinimumSize(200, 120);
        win->resize(cfg.w >= 200 && cfg.h >= 120 ? QSize(cfg.w, cfg.h) : QSize(560, 460));
        if (cfg.w >= 200 && cfg.h >= 120 && (cfg.x || cfg.y)) win->move(cfg.x, cfg.y);
        buildMenus(win, area);
        win->applyFlags();
    }
    if (!web.start(webPortNow, renderOnMain)) fprintf(stderr, "Port %d for the OBS overlay is in use.\n", webPortNow);
    else printf("OBS overlay: http://127.0.0.1:%d/  (/meter and /graph show one panel)\n", webPortNow), fflush(stdout);
    redraw();
    if (!connect.empty()) connectTo(connect);
    else if (cfg.autoConnect) {
        if (!cfg.port.empty()) connectTo(cfg.port);
        else { scanTimer->start(1000); scanForCable(); }
    }
    const int rc = app.exec();
    link_.shutdown();
    return rc;
}
