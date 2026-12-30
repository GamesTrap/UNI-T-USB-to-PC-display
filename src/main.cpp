// UT61E Display: shows live readings of a UNI-T UT61E multimeter for streaming.
#include <winsock2.h>
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <objidl.h>
#include <algorithm>
using std::min; using std::max;
#include <gdiplus.h>
#include <deque>
#include "devices.h"
#include "link.h"
#include "web.h"
using namespace Gdiplus;

enum { WM_PRESENT = WM_APP + 20 };
enum {
    ID_GRAPH = 100, ID_TOPMOST, ID_CLEAN, ID_CLEARGRAPH, ID_TEXTCOLOR, ID_BACKCOLOR, ID_DARK, ID_GREEN,
    ID_REMPOS, ID_AUTOCON, ID_REMGRAPH, ID_DISCONNECT, ID_NOPORTS, ID_EXIT, ID_VERSION, ID_LOG, ID_DEVICES,
    ID_GRAPHCOLOR, ID_WEBPORT,
    ID_SPAN = 200, ID_TRANS = 220, ID_OUTLINE = 240, ID_RATE = 260, ID_PORT = 300, TIMER_FRAME = 1, TIMER_SCAN
};
static const int SPANS[] = {5, 10, 30, 60, 300, 900};
enum { NSPANS = 6 };
static const wchar_t* const SPAN_NAMES[] = {L"5 seconds", L"10 seconds", L"30 seconds", L"1 minute", L"5 minutes", L"15 minutes"};
static const int TRANS[] = {0, 25, 50, 75, 100};
static const wchar_t* const TRANS_NAMES[] = {L"0% (solid)", L"25%", L"50%", L"75%", L"100% (no background)"};
static const DWORD RATES[] = {100, 200, 300, 500, 1000, 2000}; // ms between requests
enum { NRATES = 6 };
static const wchar_t* const RATE_NAMES[] = {L"Up to 10 per second", L"Up to 5 per second", L"Up to 3 per second (default)",
                                            L"Up to 2 per second", L"Up to 1 per second", L"At most every 2 seconds"};
static const wchar_t* const OUTLINE_NAMES[] = {L"Off", L"Thin", L"Thick"};
static const wchar_t APP[] = L"UT61E Display";

// ---------- settings ----------
struct Config {
    std::wstring file, port;
    bool rememberPos = true, autoConnect = true, rememberGraph = true;
    bool graph = true, topmost = false, clean = false;
    int span = 10, x = 0, y = 0, w = 0, h = 0;
    COLORREF text = RGB(120, 255, 180), back = RGB(14, 17, 22), trace = RGB(63, 169, 245);
    int transparency = 50, outline = 1, webPort = 6161;
    DWORD rate = 300;
    bool warned = false;

    int num(const wchar_t* s, const wchar_t* k, int d) { return (int)GetPrivateProfileIntW(s, k, d, file.c_str()); }
    COLORREF color(const wchar_t* k, COLORREF d) {
        wchar_t b[16];
        unsigned r, g, bl;
        GetPrivateProfileStringW(L"Display", k, L"", b, 16, file.c_str());
        return swscanf(b, L"#%2x%2x%2x", &r, &g, &bl) == 3 ? RGB(r, g, bl) : d;
    }
    void put(const wchar_t* s, const wchar_t* k, const std::wstring& v) {
        if (!WritePrivateProfileStringW(s, k, v.c_str(), file.c_str()) && !warned) {
            warned = true;
            MessageBoxW(NULL, (L"Settings can't be saved to\n" + file +
                L"\n\nMove the program to a folder you can write to, such as Documents.").c_str(), APP, MB_ICONWARNING);
        }
    }
    void put(const wchar_t* s, const wchar_t* k, int v) { put(s, k, std::to_wstring(v)); }
    static std::wstring hex(COLORREF c) {
        wchar_t b[16];
        wsprintfW(b, L"#%02X%02X%02X", GetRValue(c), GetGValue(c), GetBValue(c));
        return b;
    }
    static bool has(const std::wstring& f, const wchar_t* s, const wchar_t* k) {
        wchar_t b[8];
        GetPrivateProfileStringW(s, k, L"\x1", b, 8, f.c_str());
        return b[0] != 1;
    }
    // Up to version 1.3 the settings were in config.ini, a name the Siglent scope program used too.
    // Take them over only if they are ours; the old file stays as it is.
    void importOld(const std::wstring& old) {
        if (!has(old, L"Connection", L"LastPort") || !CopyFileW(old.c_str(), file.c_str(), TRUE)) return;
        if (!has(old, L"Connection", L"LastDevice")) return;
        // Both programs wrote to it: drop everything that may be the scope's
        auto drop = [&](const wchar_t* s, const wchar_t* k) { WritePrivateProfileStringW(s, k, NULL, file.c_str()); };
        drop(L"Window", NULL); drop(L"OBS", NULL);
        for (auto k : {L"LastDevice", L"Address", L"RefreshEveryMs", L"AutoConnect"}) drop(L"Connection", k);
        for (auto k : {L"Panel", L"BackColor", L"FrameColor", L"Transparency", L"Outline"}) drop(L"Display", k);
    }
    void load() {
        std::vector<wchar_t> p(32768);
        GetModuleFileNameW(NULL, p.data(), (DWORD)p.size());
        file = p.data();
        const std::wstring dir = file.substr(0, file.find_last_of(L'\\') + 1);
        file = dir + L"Uni-T config.ini";
        if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) importOld(dir + L"config.ini");
        wchar_t b[64];
        GetPrivateProfileStringW(L"Connection", L"LastPort", L"", b, 64, file.c_str());
        port = b;
        autoConnect = num(L"Connection", L"AutoConnect", 1);
        rememberPos = num(L"Window", L"RememberPosition", 1);
        if (rememberPos) {
            x = num(L"Window", L"X", 0); y = num(L"Window", L"Y", 0);
            w = num(L"Window", L"Width", 0); h = num(L"Window", L"Height", 0);
        }
        topmost = num(L"Window", L"AlwaysOnTop", 0);
        clean = num(L"Window", L"HideFrame", 0);
        rememberGraph = num(L"Graph", L"RememberState", 1);
        if (rememberGraph) graph = num(L"Graph", L"Visible", 1);
        span = num(L"Graph", L"TimeSpan", 10);
        if (std::find(std::begin(SPANS), std::end(SPANS), span) == std::end(SPANS)) span = 10;
        text = color(L"TextColor", text);
        back = color(L"BackColor", back);
        trace = color(L"GraphColor", trace);
        transparency = max(0, min(100, num(L"Display", L"Transparency", 50)));
        outline = max(0, min(2, num(L"Display", L"TextOutline", 1)));
        webPort = num(L"WEB", L"Port", num(L"OBS", L"Port", 6161)); // [OBS] is the name used before
        cableLogOn = num(L"Log", L"CableLog", 0) != 0;
        rate = num(L"Connection", L"ReadingRate", 300);
        if (std::find(std::begin(RATES), std::end(RATES), rate) == std::end(RATES)) rate = 300;
        pollMs = rate;
    }
    void save() {
        put(L"Connection", L"LastPort", port);
        put(L"Connection", L"AutoConnect", autoConnect);
        put(L"Window", L"RememberPosition", rememberPos);
        if (rememberPos && w > 0) {
            put(L"Window", L"X", x); put(L"Window", L"Y", y);
            put(L"Window", L"Width", w); put(L"Window", L"Height", h);
        }
        put(L"Window", L"AlwaysOnTop", topmost);
        put(L"Window", L"HideFrame", clean);
        put(L"Graph", L"RememberState", rememberGraph);
        if (rememberGraph) put(L"Graph", L"Visible", graph);
        put(L"Graph", L"TimeSpan", span);
        put(L"Display", L"TextColor", hex(text));
        put(L"Display", L"BackColor", hex(back));
        put(L"Display", L"GraphColor", hex(trace));
        put(L"Display", L"Transparency", transparency);
        put(L"Display", L"TextOutline", outline);
        put(L"WEB", L"Port", webPort);
        WritePrivateProfileStringW(L"OBS", NULL, NULL, file.c_str()); // drop the old section name
        put(L"Log", L"CableLog", cableLogOn);
        put(L"Connection", L"ReadingRate", (int)rate);
    }
};

// ---------- state ----------
struct Sample { double t, v; bool valid; int over; };
static Config cfg;
static Link link_;
static WebServer web;
static LinkState state = LINK_OFF;
static Reading cur;
static bool have = false;
static std::deque<Sample> samples;
static HWND wnd;
static HMENU menu, portMenu;
static std::vector<std::wstring> portIds;

static double now() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / f.QuadPart;
}
static Color col(COLORREF c, int a = 255) { return Color(a, GetRValue(c), GetGValue(c), GetBValue(c)); }
static COLORREF mix(COLORREF a, COLORREF b, double k) { // solid blend, so chroma keying stays clean
    auto m = [&](int x, int y) { return (int)(x + (y - x) * k); };
    return RGB(m(GetRValue(a), GetRValue(b)), m(GetGValue(a), GetGValue(b)), m(GetBValue(a), GetBValue(b)));
}

// ---------- drawing ----------

static float outlineWidth(float px) { return cfg.outline ? max(cfg.outline == 1 ? 1.6f : 3.f, px * (cfg.outline == 1 ? 0.10f : 0.20f)) : 0; }
static COLORREF contrast(COLORREF c) { // outline color: black around light text, white around dark text
    return GetRValue(c) * 3 + GetGValue(c) * 6 + GetBValue(c) > 1100 ? RGB(0, 0, 0) : RGB(255, 255, 255);
}

// Returns the width of the text.
static float label(Graphics& g, const std::wstring& s, float px, RectF r, StringAlignment ha, COLORREF c, int style = FontStyleBold, bool outline = true) {
    if (px < 4 || s.empty()) return 0;
    static FontFamily segoe(L"Segoe UI");
    const FontFamily* ff = segoe.IsAvailable() ? &segoe : FontFamily::GenericSansSerif();
    StringFormat sf(StringFormat::GenericTypographic());
    sf.SetFormatFlags(StringFormatFlagsNoWrap | StringFormatFlagsNoClip | StringFormatFlagsMeasureTrailingSpaces);
    sf.SetAlignment(ha);
    sf.SetLineAlignment(StringAlignmentCenter);
    Font f(ff, px, style, UnitPixel);
    RectF box;
    g.MeasureString(s.c_str(), -1, &f, PointF(0, 0), &sf, &box);
    SolidBrush b(col(c));
    const float o = outline ? outlineWidth(px) : 0;
    if (o > 0) {
        GraphicsPath p;
        p.AddString(s.c_str(), -1, ff, style, px, r, &sf);
        Pen pen(col(contrast(c)), o);
        pen.SetLineJoin(LineJoinRound);
        g.DrawPath(&pen, &p);
        g.FillPath(&b, &p);
    } else g.DrawString(s.c_str(), -1, &f, r, &sf, &b);
    return box.Width;
}

static void roundRect(GraphicsPath& p, RectF r, float d) {
    d = min(d, min(r.Width, r.Height));
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
    p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    p.CloseFigure();
}
// Rounded box: see-through background, solid colored border
static void panel(Graphics& g, RectF r, COLORREF border, float line) {
    GraphicsPath p;
    roundRect(p, r, min(r.Width, r.Height) * 0.16f);
    if (cfg.transparency < 100) {
        SolidBrush b(col(cfg.back, 255 - cfg.transparency * 255 / 100));
        g.FillPath(&b, &p);
    }
    Pen pen(col(border), line);
    g.DrawPath(&pen, &p);
}

// Seven-segment glyph in a cell of w x h. Bits: a b c d e f g = 1 2 4 8 16 32 64
static int segments(wchar_t c) {
    static const int d[] = {63, 6, 91, 79, 102, 109, 125, 7, 127, 111};
    if (c >= L'0' && c <= L'9') return d[c - L'0'];
    return c == L'-' ? 64 : c == L'O' ? 63 : c == L'L' ? 56 : c == L'U' ? 62 : 0;
}
static void glyph(Graphics& g, Brush* b, Pen* pen, wchar_t ch, float x, float y, float w, float h) {
    const float t = w * 0.19f, gap = t * 0.10f, k = t / 2, mid = h / 2;
    auto seg = [&](float x1, float y1, float x2, float y2) {
        PointF p[6];
        if (y1 == y2) {
            x1 += gap; x2 -= gap;
            p[0] = {x1, y1}; p[1] = {x1 + k, y1 - k}; p[2] = {x2 - k, y1 - k};
            p[3] = {x2, y1}; p[4] = {x2 - k, y1 + k}; p[5] = {x1 + k, y1 + k};
        } else {
            y1 += gap; y2 -= gap;
            p[0] = {x1, y1}; p[1] = {x1 + k, y1 + k}; p[2] = {x1 + k, y2 - k};
            p[3] = {x1, y2}; p[4] = {x1 - k, y2 - k}; p[5] = {x1 - k, y1 + k};
        }
        for (auto& q : p) { q.X += x + (mid - q.Y) * 0.06f; q.Y += y; } // slight slant
        if (pen) g.DrawPolygon(pen, p, 6);
        if (b) g.FillPolygon(b, p, 6);
    };
    const int m = segments(ch);
    const float L = k, R = w - k, T = k, B = h - k;
    if (m & 1) seg(L, T, R, T);
    if (m & 2) seg(R, T, R, mid);
    if (m & 4) seg(R, mid, R, B);
    if (m & 8) seg(L, B, R, B);
    if (m & 16) seg(L, mid, L, B);
    if (m & 32) seg(L, T, L, mid);
    if (m & 64) seg(L, mid, R, mid);
}

static std::wstring statusText() {
    std::wstring p = link_.port() == HID_PORT ? L"USB cable" : link_.port();
    switch (state) {
        case LINK_OPENING: return L"Connecting to " + p + L"...";
        case LINK_NOT_FOUND: return p + L" not found, retrying...";
        case LINK_BUSY: return p + L" is in use by another program";
        case LINK_WAITING: return L"No data on " + p + L". Is the meter on?";
        case LINK_UNREADABLE: return cableLogOn ? L"Cable data not readable, see cable-log.txt" : L"Cable data not readable (Help menu: log)";
        case LINK_OK: return L"";
        default: return cfg.port.empty() ? L"Plug in the USB cable or right-click to pick a port" : L"Disconnected";
    }
}

static void drawReading(Graphics& g, RectF r) {
    const float topH = min(r.Height * 0.24f, r.Width * 0.11f);
    const COLORREF dim = mix(cfg.back, cfg.text, 0.6);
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
    label(g, live ? cur.mode : statusText(), live ? px : px * 0.68f, RectF(r.X, r.Y, r.Width, topH), StringAlignmentNear, cfg.text);
    label(g, flags, px * 0.58f, RectF(r.X, r.Y, r.Width, topH), StringAlignmentFar, dim);

    // Digits: sign + 5 cells + decimal point, always the same size so nothing jumps
    RectF a(r.X, r.Y + topH, r.Width, r.Height - topH);
    float h = a.Height * 0.86f, w = h * 0.54f, pitch = w * 1.24f;
    const float need = pitch * 5 + w * 0.62f + w * 0.2f + w * 1.9f; // digits, sign, point, unit
    if (need > a.Width) { float k = a.Width / need; h *= k; w *= k; pitch *= k; }
    const float unitW = w * 1.9f, y = a.Y + (a.Height - h) / 2;
    const float total = pitch * 5 + w * 0.82f + unitW;
    float x = a.X + (a.Width + total) / 2 - unitW; // right edge of the digits
    std::wstring s = live ? cur.text : L"-----";
    const COLORREF ink = live ? cfg.text : mix(cfg.back, cfg.text, 0.35);
    const bool neg = live && s[0] == L'-';
    if (neg) s.erase(0, 1);
    const float dot = w * 0.21f, right = x;
    auto digits = [&](Brush* b, Pen* pen) {
        x = right;
        for (int i = (int)s.size() - 1; i >= 0; i--) {
            if (s[i] == L'.') { // the point sits in the gap between two digits
                const RectF d(x + (pitch - w) / 2 - dot * 0.72f - h * 0.03f, y + h - dot, dot, dot);
                if (pen) g.DrawEllipse(pen, d);
                if (b) g.FillEllipse(b, d);
                continue;
            }
            x -= pitch;
            glyph(g, b, pen, s[i], x + (pitch - w) / 2, y, w, h);
        }
        if (neg) glyph(g, b, pen, L'-', x - w * 0.55f, y, w * 0.6f, h);
    };
    if (cfg.outline) { // all outlines first, so none covers a neighboring segment
        Pen pen(col(contrast(cfg.text)), max(2.f, w * (cfg.outline == 1 ? 0.10f : 0.18f)));
        pen.SetLineJoin(LineJoinRound);
        digits(NULL, &pen);
    }
    SolidBrush b(col(ink));
    digits(&b, NULL);
    if (live)
        label(g, cur.unit, h * 0.40f, RectF(a.X + (a.Width + total) / 2 - unitW, y + h * 0.42f, unitW * 1.2f, h * 0.62f),
              StringAlignmentNear, cfg.text);
}

static std::wstring si(double v, double step, const std::wstring& unit) {
    struct P { double m; const wchar_t* s; };
    static const P ps[] = {{1e6, L"M"}, {1e3, L"k"}, {1, L""}, {1e-3, L"m"}, {1e-6, L"\u00B5"}, {1e-9, L"n"}, {1e-12, L"p"}};
    P p = ps[2];
    double a = fabs(v) < step / 2 ? 0 : fabs(v);
    if (!a) v = 0;
    else if (unit != L"%") for (auto& q : ps) { p = q; if (a >= q.m * 0.9999) break; }
    int dec = max(0, min(6, (int)ceil(-log10(step / p.m) - 1e-6)));
    if (!a) dec = 0;
    wchar_t b[64];
    swprintf(b, 64, L"%.*f ", dec, v / p.m);
    return b + std::wstring(a ? p.s : L"") + unit;
}

struct GraphView {
    RectF all, plot;          // the panel's inside, and the area of the line
    float px = 0, axisW = 0;
    double lo = 0, hi = 0;
    bool any = false, over = false, under = false;
    float edge() const { return max(3.f, plot.Height * 0.05f); } // distance of the OL line from the border
    float y(double v) const { return plot.Y + (float)((hi - v) / (hi - lo)) * plot.Height; }
    float top() const { return plot.Y + edge(); }
    float bottom() const { return plot.Y + plot.Height - edge(); }
    bool usable() const { return plot.Width >= 20 && plot.Height >= 15; }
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
    const float px = gv.px = max(12.f, min(r.Height * 0.10f, r.Width * 0.030f));
    gv.axisW = px * 5.4f;
    gv.plot = RectF(r.X, r.Y + px * 2.0f, r.Width - gv.axisW, r.Height - px * 2.0f);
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

static void drawAxes(Graphics& g, const GraphView& gv) {
    const RectF r = gv.all, p = gv.plot;
    const float px = gv.px;
    const bool live = have && state == LINK_OK;
    const COLORREF white = contrast(cfg.back) == RGB(0, 0, 0) ? RGB(20, 24, 30) : RGB(235, 240, 246), dim = mix(cfg.back, white, cfg.outline ? 0.88 : 0.7);
    const int small = cfg.outline ? FontStyleBold : FontStyleRegular; // thin letters drown in their outline

    // Title and unit at the top left, time span at the top right
    const RectF head(r.X, r.Y, r.Width, px * 1.7f);
    std::wstring title = have || !samples.empty() ? cur.mode : L"GRAPH";
    CharLowerBuffW(&title[0], (DWORD)title.size());
    title[0] = (wchar_t)towupper(title[0]);
    if (title.size() > 3 && title[2] == L' ') title[1] = (wchar_t)towupper(title[1]), title[3] = (wchar_t)towupper(title[3]); // "DC Voltage"
    const float tw = label(g, title, px * 1.25f, head, StringAlignmentNear, white, FontStyleRegular);
    if (!cur.baseUnit.empty())
        label(g, cur.baseUnit, px * 1.1f, RectF(r.X + tw + px * 0.5f, head.Y, r.Width, head.Height), StringAlignmentNear, dim, small);
    const int n = (int)(std::find(std::begin(SPANS), std::end(SPANS), cfg.span) - std::begin(SPANS));
    label(g, SPAN_NAMES[n], px, head, StringAlignmentFar, dim, small);
    if (!gv.usable()) return;

    // Box with the value scale on its right side
    const RectF box(p.X, p.Y, r.X + r.Width - p.X, p.Height);
    GraphicsPath frame;
    roundRect(frame, box, min(box.Width, box.Height) * 0.14f);
    Pen border(col(cfg.trace, 150), 1), sep(col(cfg.trace, 110), 1), grid(col(white, 45), 1);
    float tagY = -1000;
    std::wstring tag;
    if (live) {
        tag = cur.over ? cur.text : cur.text + L" " + cur.unit;
        if (cur.over) tagY = cur.over > 0 ? gv.top() : gv.bottom();
        else if (!samples.empty() && samples.back().valid) tagY = gv.y(samples.back().v);
    }
    const float tx = p.X + p.Width, th = px * 1.6f;
    if (tagY > -1000) tagY = max(p.Y + th / 2 + 1, min(p.Y + p.Height - th / 2 - 1, tagY)); // keep the tag inside the box
    if (gv.any) {
        const double lo = gv.lo, hi = gv.hi;
        const double want = (hi - lo) / max(2.f, min(6.f, p.Height / (px * 2.2f)));
        const double mag = pow(10, floor(log10(want)));
        const double step = mag * (want / mag <= 1 ? 1 : want / mag <= 2 ? 2 : want / mag <= 5 ? 5 : 10);
        for (double v = ceil(lo / step) * step; v <= hi; v += step) {
            const float y = gv.y(v);
            if (y < p.Y + px * 0.8f || y > p.Y + p.Height - px * 0.8f) continue;
            if ((gv.over && y < gv.top() + px * 1.2f) || (gv.under && y > gv.bottom() - px * 1.2f)) continue;
            g.DrawLine(&grid, p.X + 1, y, tx, y);
            if (fabs(y - tagY) < px * 1.8f) continue;
            label(g, si(v, step, cur.baseUnit), px, RectF(tx + px * 0.4f, y - px, gv.axisW, px * 2), StringAlignmentNear, dim, small);
        }
    }
    auto edgeLabel = [&](const wchar_t* s, float y) {
        if (fabs(y - tagY) >= px * 1.8f)
            label(g, s, px, RectF(tx + px * 0.4f, y - px, gv.axisW, px * 2), StringAlignmentNear, dim, small);
    };
    if (gv.over) edgeLabel(L"OL", gv.top());
    if (gv.under) edgeLabel(cur.baseUnit == L"Hz" ? L"UL" : L"-OL", gv.bottom());
    g.DrawLine(&sep, tx, p.Y, tx, p.Y + p.Height);
    g.DrawPath(&border, &frame);
    if (tagY > -1000) { // the current value
        const RectF t(tx, tagY - th / 2, gv.axisW, th);
        GraphicsPath tp;
        roundRect(tp, t, th * 0.35f);
        SolidBrush tb(col(cfg.trace));
        g.FillPath(&tb, &tp);
        const COLORREF ink = contrast(cfg.trace);
        const float tpx = min(px, gv.axisW / max((size_t)1, tag.size()) * 1.55f);
        label(g, tag, tpx, RectF(tx, t.Y, t.Width, th), StringAlignmentCenter, ink, FontStyleBold, false);
    }
}

static void drawLine(Graphics& g, const GraphView& gv) {
    if (!gv.usable()) return;
    const RectF p = gv.plot;
    const double t0 = now() - cfg.span;
    GraphicsPath clip; // follows the rounded corners of the box
    roundRect(clip, RectF(p.X, p.Y, gv.all.X + gv.all.Width - p.X, p.Height), min(gv.all.Width, p.Height) * 0.14f);
    g.SetClip(&clip);
    g.SetClip(p, CombineModeIntersect);
    const float line = max(2.f, gv.all.Height * 0.013f);
    Pen pen(col(cfg.trace), line), halo(col(contrast(cfg.trace)), line + (cfg.outline == 1 ? 2.f : 4.f));
    pen.SetLineJoin(LineJoinRound);
    halo.SetLineJoin(LineJoinRound);
    SolidBrush fill(col(cfg.trace, 45));
    std::vector<PointF> pts;
    auto flush = [&] {
        if (pts.size() > 1) {
            std::vector<PointF> area(pts);
            area.push_back(PointF(pts.back().X, p.Y + p.Height));
            area.push_back(PointF(pts.front().X, p.Y + p.Height));
            g.FillPolygon(&fill, area.data(), (int)area.size());
            if (cfg.outline) g.DrawLines(&halo, pts.data(), (int)pts.size());
            g.DrawLines(&pen, pts.data(), (int)pts.size());
        }
        pts.clear();
    };
    for (size_t i = 0; i < samples.size(); i++) {
        if (i + 1 < samples.size() && samples[i + 1].t < t0) continue;
        if (i && samples[i].t - samples[i - 1].t > 5.5) flush(); // the cable or meter was off
        const int o = place(i);
        if (o == 2) continue;
        pts.push_back(PointF(p.X + (float)((samples[i].t - t0) / cfg.span) * p.Width,
                             o > 0 ? gv.top() : o < 0 ? gv.bottom() : gv.y(samples[i].v)));
    }
    // Hold the newest value up to "now" so the line moves on every frame
    if (!pts.empty() && state == LINK_OK) pts.push_back(PointF(p.X + p.Width, pts.back().Y));
    flush();
    g.ResetClip();
}

// ---------- surfaces ----------
struct Surface { // off-screen picture with transparency (premultiplied)
    HDC dc = NULL; HBITMAP bmp = NULL; HGDIOBJ old = NULL; DWORD* bits = NULL; int w = 0, h = 0;
    void fit(int nw, int nh) {
        if (w == nw && h == nh) return;
        if (dc) { SelectObject(dc, old); DeleteObject(bmp); DeleteDC(dc); }
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof bi.bmiHeader;
        bi.bmiHeader.biWidth = w = nw; bi.bmiHeader.biHeight = -(h = nh);
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
        dc = CreateCompatibleDC(NULL);
        bmp = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, (void**)&bits, NULL, 0);
        old = SelectObject(dc, bmp);
    }
};
static unsigned version = 1; // goes up when text, digits, axes or settings change

// One place the overlay is shown: the window, or one of the pages for OBS.
struct Canvas {
    Surface still, frame;    // everything but the line; the finished picture
    GraphView shown;
    unsigned drawn = 0;
    // backdrop: 0 transparent, 1 checkerboard (stands for "see-through" in a normal window)
    void render(int w, int h, int view, int backdrop) {
        if (!still.bits || still.w != w || still.h != h) { still.fit(w, h); frame.fit(w, h); drawn = 0; }
        if (!still.bits || !frame.bits) return;
        const float line = max(1.5f, min(w, h) * 0.005f), o = line / 2 + 1, gap = max(4.f, min(w, h) * 0.02f);
        const RectF all(o, o, w - 2 * o, h - 2 * o);
        RectF mp = all, gp = all;
        if (view == VIEW_BOTH) {
            mp.Height = min(all.Height * 0.50f, all.Width * 0.44f);
            gp.Y += mp.Height + gap; gp.Height -= mp.Height + gap;
        }
        auto inside = [](RectF r) { const float m = max(5.f, min(r.Width, r.Height) * 0.06f); return RectF(r.X + m * 1.3f, r.Y + m, r.Width - 2.6f * m, r.Height - 2 * m); };
        GraphView gv;
        bool stale = drawn != version;
        if (view & VIEW_GRAPH) {
            gv = graphView(inside(gp));
            if (gv.lo != shown.lo || gv.hi != shown.hi || gv.any != shown.any || gv.over != shown.over || gv.under != shown.under) stale = true;
            shown = gv;
        }
        if (stale) {
            Bitmap b(w, h, w * 4, PixelFormat32bppPARGB, (BYTE*)still.bits);
            Graphics g(&b);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            g.SetPixelOffsetMode(PixelOffsetModeHalf);
            g.SetTextRenderingHint(TextRenderingHintAntiAlias);
            g.Clear(cfg.transparency ? Color(0, 0, 0, 0) : col(cfg.back));
            if (backdrop && cfg.transparency) {
                HatchBrush hb(HatchStyleLargeCheckerBoard, Color(255, 70, 74, 80), Color(255, 92, 96, 102));
                g.FillRectangle(&hb, 0, 0, w, h);
            }
            if (view & VIEW_METER) { panel(g, mp, cfg.text, line); drawReading(g, inside(mp)); }
            if (view & VIEW_GRAPH) { panel(g, gp, cfg.trace, line); drawAxes(g, gv); }
            g.Flush(FlushIntentionSync);
            drawn = version;
        }
        memcpy(frame.bits, still.bits, (size_t)w * h * 4);
        if (view & VIEW_GRAPH) {
            Bitmap b(w, h, w * 4, PixelFormat32bppPARGB, (BYTE*)frame.bits);
            Graphics g(&b);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            g.SetPixelOffsetMode(PixelOffsetModeHalf);
            drawLine(g, gv);
            g.Flush(FlushIntentionSync);
        }
    }
};
static Canvas winCanvas, webCanvas[4];

static void paint(HDC dc, int w, int h) {
    winCanvas.render(w, h, cfg.graph ? VIEW_BOTH : VIEW_METER, 1);
    BitBlt(dc, 0, 0, w, h, winCanvas.frame.dc, 0, 0, SRCCOPY);
}
// Without title bar and menu the window itself is see-through
static void presentLayered() {
    RECT r;
    GetWindowRect(wnd, &r);
    const int w = r.right - r.left, h = r.bottom - r.top;
    if (w <= 0 || h <= 0 || IsIconic(wnd)) return;
    winCanvas.render(w, h, cfg.graph ? VIEW_BOTH : VIEW_METER, 0);
    DWORD* p = winCanvas.frame.bits;
    if (!p) return;
    for (int i = 0; i < w * h; i++) if (!(p[i] >> 24)) p[i] = 0x01000000; // fully clear pixels would let clicks through
    POINT zero = {0, 0};
    SIZE sz = {w, h};
    BLENDFUNCTION bf = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(wnd, NULL, NULL, &sz, winCanvas.frame.dc, &zero, 0, &bf, ULW_ALPHA);
}
static void renderJob(RenderJob& j) {
    int view = j.view;
    if (view == VIEW_BOTH && !cfg.graph) view = VIEW_METER;
    const bool moving = (view & VIEW_GRAPH) && state == LINK_OK;
    j.version = version;
    if (!moving && j.have == version) return;
    Canvas& c = webCanvas[j.view];
    if (c.frame.bits && view != j.view) c.drawn = 0; // graph was switched off for this page
    c.render(j.w, j.h, view, 0);
    if (!c.frame.bits) return;
    const size_t n = (size_t)j.w * j.h;
    j.rgba.resize(n * 4);
    BYTE* o = j.rgba.data();
    for (size_t i = 0; i < n; i++, o += 4) {
        const DWORD p = c.frame.bits[i], a = p >> 24;
        DWORD R = p >> 16 & 255, G = p >> 8 & 255, B = p & 255;
        if (a && a < 255) { R = min(255ul, (R * 255 + a / 2) / a); G = min(255ul, (G * 255 + a / 2) / a); B = min(255ul, (B * 255 + a / 2) / a); }
        o[0] = (BYTE)R; o[1] = (BYTE)G; o[2] = (BYTE)B; o[3] = (BYTE)a;
    }
    j.changed = true;
}

// ---------- actions ----------
static bool presentPosted = false;
static void showFrame() { // the line moved; repaint soon
    if (!cfg.clean) InvalidateRect(wnd, NULL, FALSE);
    else if (!presentPosted) presentPosted = PostMessageW(wnd, WM_PRESENT, 0, 0);
}
static void redraw() { version++; showFrame(); }
static void updateTimer() {
    // ~60 frames per second while the graph moves, otherwise only redraw on new readings
    if (cfg.graph && state == LINK_OK) SetTimer(wnd, TIMER_FRAME, 15, NULL);
    else KillTimer(wnd, TIMER_FRAME);
}
static void setState(LinkState s) {
    state = s;
    if (s != LINK_OK) { have = false; SetWindowTextW(wnd, APP); }
    updateTimer();
    redraw();
}
static void connectTo(const std::wstring& port) {
    if (port != cfg.port) { cfg.port = port; cfg.save(); }
    samples.clear();
    link_.open(wnd, port);
    setState(LINK_OPENING);
}
static void capturePos() {
    WINDOWPLACEMENT p = {sizeof p};
    if (!GetWindowPlacement(wnd, &p)) return;
    RECT r = p.rcNormalPosition;
    cfg.x = r.left; cfg.y = r.top; cfg.w = r.right - r.left; cfg.h = r.bottom - r.top;
}
static void applyFrame() {
    const LONG frame = WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;
    LONG st = GetWindowLongW(wnd, GWL_STYLE);
    SetWindowLongW(wnd, GWL_STYLE, cfg.clean ? (st & ~frame) | WS_POPUP : (st & ~WS_POPUP) | frame);
    LONG ex = GetWindowLongW(wnd, GWL_EXSTYLE);
    SetWindowLongW(wnd, GWL_EXSTYLE, cfg.clean ? ex | WS_EX_LAYERED : ex & ~WS_EX_LAYERED);
    SetMenu(wnd, cfg.clean ? NULL : menu);
    SetWindowPos(wnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    redraw();
}
static void applyTopmost() {
    SetWindowPos(wnd, cfg.topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}
static bool pickColor(COLORREF& c) {
    static COLORREF custom[16];
    CHOOSECOLORW cc = {sizeof cc};
    cc.hwndOwner = wnd; cc.rgbResult = c; cc.lpCustColors = custom; cc.Flags = CC_RGBINIT | CC_FULLOPEN;
    if (!ChooseColorW(&cc)) return false;
    c = cc.rgbResult;
    return true;
}

static void buildMenu() {
    menu = CreateMenu();
    portMenu = CreatePopupMenu();
    HMENU view = CreatePopupMenu(), span = CreatePopupMenu(), opt = CreatePopupMenu();
    for (int i = 0; i < NSPANS; i++) AppendMenuW(span, MF_STRING, ID_SPAN + i, SPAN_NAMES[i]);
    AppendMenuW(view, MF_STRING, ID_GRAPH, L"Show &graph\tG");
    AppendMenuW(view, MF_POPUP, (UINT_PTR)span, L"Graph time &span");
    AppendMenuW(view, MF_STRING, ID_CLEARGRAPH, L"&Clear graph\tC");
    AppendMenuW(view, MF_SEPARATOR, 0, NULL);
    AppendMenuW(view, MF_STRING, ID_CLEAN, L"&Hide title bar and menu\tF11");
    AppendMenuW(view, MF_STRING, ID_TOPMOST, L"Always on &top\tT");
    AppendMenuW(view, MF_SEPARATOR, 0, NULL);
    HMENU trans = CreatePopupMenu(), outl = CreatePopupMenu(), help = CreatePopupMenu(), rate = CreatePopupMenu();
    for (int i = 0; i < NRATES; i++) AppendMenuW(rate, MF_STRING, ID_RATE + i, RATE_NAMES[i]);
    for (int i = 0; i < 5; i++) AppendMenuW(trans, MF_STRING, ID_TRANS + i, TRANS_NAMES[i]);
    for (int i = 0; i < 3; i++) AppendMenuW(outl, MF_STRING, ID_OUTLINE + i, OUTLINE_NAMES[i]);
    AppendMenuW(view, MF_POPUP, (UINT_PTR)trans, L"Background trans&parency");
    AppendMenuW(view, MF_POPUP, (UINT_PTR)outl, L"Text &outline");
    AppendMenuW(view, MF_STRING, ID_TEXTCOLOR, L"Te&xt color...");
    AppendMenuW(view, MF_STRING, ID_BACKCOLOR, L"&Background color...");
    AppendMenuW(view, MF_STRING, ID_GRAPHCOLOR, L"G&raph color...");
    AppendMenuW(view, MF_STRING, ID_DARK, L"&Dark colors");
    AppendMenuW(view, MF_STRING, ID_GREEN, L"Gr&een screen colors");
    AppendMenuW(opt, MF_POPUP, (UINT_PTR)rate, L"&Maximum reading rate");
    AppendMenuW(opt, MF_SEPARATOR, 0, NULL);
    AppendMenuW(opt, MF_STRING, ID_REMPOS, L"Remember window &position");
    AppendMenuW(opt, MF_STRING, ID_AUTOCON, L"&Auto-connect to last port");
    AppendMenuW(opt, MF_STRING, ID_REMGRAPH, L"Remember &graph on/off");
    AppendMenuW(opt, MF_SEPARATOR, 0, NULL);
    AppendMenuW(opt, MF_STRING, ID_WEBPORT, L"&Web port...");
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)portMenu, L"&Connection");
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)view, L"&View");
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)opt, L"&Options");
    AppendMenuW(help, MF_STRING, ID_VERSION, L"UT61E Display, version " TEXT(APP_VERSION));
    AppendMenuW(help, MF_STRING, ID_DEVICES, L"&Supported Uni-T devices...");
    AppendMenuW(help, MF_SEPARATOR, 0, NULL);
    AppendMenuW(help, MF_STRING, ID_LOG, L"Write cable-log.txt when the cable has &problems");
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)help, L"&Help");
}
static void refreshMenu() {
    while (DeleteMenu(portMenu, 0, MF_BYPOSITION)) {}
    portIds.clear();
    const std::wstring active = link_.port();
    auto add = [&](const std::wstring& id, const std::wstring& text) {
        AppendMenuW(portMenu, MF_STRING | (id == active ? MF_CHECKED : 0), ID_PORT + portIds.size(), text.c_str());
        portIds.push_back(id);
    };
    add(HID_PORT, !findHidCables().empty() ? L"UNI-T USB cable" : L"UNI-T USB cable (not detected)");
    for (auto& p : listComPorts()) add(p.name, p.name + L"  (" + p.driver + L")");
    AppendMenuW(portMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(portMenu, MF_STRING | (active.empty() ? MF_GRAYED : 0), ID_DISCONNECT, L"&Disconnect");
    AppendMenuW(portMenu, MF_STRING, ID_EXIT, L"E&xit");
    auto check = [](int id, bool on) { CheckMenuItem(menu, id, on ? MF_CHECKED : MF_UNCHECKED); };
    check(ID_GRAPH, cfg.graph); check(ID_TOPMOST, cfg.topmost); check(ID_CLEAN, cfg.clean);
    check(ID_REMPOS, cfg.rememberPos); check(ID_LOG, cableLogOn); check(ID_AUTOCON, cfg.autoConnect); check(ID_REMGRAPH, cfg.rememberGraph);
    for (int i = 0; i < 5; i++) check(ID_TRANS + i, cfg.transparency == TRANS[i]);
    for (int i = 0; i < 3; i++) check(ID_OUTLINE + i, cfg.outline == i);
    for (int i = 0; i < NRATES; i++) check(ID_RATE + i, cfg.rate == RATES[i]);
    for (int i = 0; i < NSPANS; i++) check(ID_SPAN + i, cfg.span == SPANS[i]);
}
static void contextMenu(int x, int y) {
    HMENU m = CreatePopupMenu();
    static const wchar_t* const names[] = {L"&Connection", L"&View", L"&Options", L"&Help"};
    for (int i = 0; i < 4; i++) AppendMenuW(m, MF_POPUP, (UINT_PTR)GetSubMenu(menu, i), names[i]);
    TrackPopupMenu(m, TPM_RIGHTBUTTON, x, y, 0, wnd, NULL);
    for (int i = 0; i < 4; i++) RemoveMenu(m, 0, MF_BYPOSITION); // the submenus belong to the menu bar
    DestroyMenu(m);
}

// Small dialog (built in memory, so no resource file is needed) asking for the web port. Returns 0 if cancelled.
enum { IDC_WEBPORT = 101 };
static INT_PTR CALLBACK webPortProc(HWND h, UINT m, WPARAM w, LPARAM) {
    switch (m) {
        case WM_INITDIALOG:
            SendDlgItemMessageW(h, IDC_WEBPORT, EM_LIMITTEXT, 5, 0);
            SetDlgItemInt(h, IDC_WEBPORT, cfg.webPort, FALSE);
            SendDlgItemMessageW(h, IDC_WEBPORT, EM_SETSEL, 0, -1);
            SetFocus(GetDlgItem(h, IDC_WEBPORT));
            return FALSE; // the focus is set here
        case WM_COMMAND:
            if (LOWORD(w) == IDOK) {
                BOOL ok;
                const UINT v = GetDlgItemInt(h, IDC_WEBPORT, &ok, FALSE);
                if (!ok || v < 1024 || v > 65535) {
                    MessageBoxW(h, L"Enter a port between 1024 and 65535.", APP, MB_ICONWARNING);
                    SetFocus(GetDlgItem(h, IDC_WEBPORT));
                } else EndDialog(h, v);
                return TRUE;
            }
            if (LOWORD(w) == IDCANCEL) { EndDialog(h, 0); return TRUE; }
            return FALSE;
    }
    return FALSE;
}
static int askWebPort() {
    std::vector<WORD> d;
    auto w16 = [&](WORD x) { d.push_back(x); };
    auto w32 = [&](DWORD x) { w16(LOWORD(x)); w16(HIWORD(x)); };
    auto str = [&](const wchar_t* t) { while (*t) w16(*t++); w16(0); };
    auto item = [&](DWORD style, short x, short y, short cx, short cy, WORD id, WORD cls, const wchar_t* text) {
        if (d.size() & 1) w16(0); // items start on a DWORD boundary
        w32(style | WS_CHILD | WS_VISIBLE); w32(0);
        w16(x); w16(y); w16(cx); w16(cy); w16(id);
        w16(0xFFFF); w16(cls); str(text); w16(0);
    };
    w32(DS_MODALFRAME | DS_CENTER | DS_SETFONT | WS_POPUP | WS_CAPTION | WS_SYSMENU); w32(0);
    w16(4); w16(0); w16(0); w16(214); w16(66); // 4 items, position, size (dialog units)
    w16(0); w16(0); str(L"Web port");     // no menu, default class, title
    w16(9); str(L"Segoe UI");
    item(SS_LEFT, 8, 8, 198, 10, (WORD)-1, 0x0082, L"Port of the page for the OBS Browser source:");
    item(WS_TABSTOP | WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL, 8, 22, 60, 14, IDC_WEBPORT, 0x0081, L"");
    item(WS_TABSTOP | BS_DEFPUSHBUTTON, 92, 44, 54, 14, IDOK, 0x0080, L"OK");
    item(WS_TABSTOP | BS_PUSHBUTTON, 152, 44, 54, 14, IDCANCEL, 0x0080, L"Cancel");
    return (int)DialogBoxIndirectParamW(GetModuleHandleW(NULL), (LPCDLGTEMPLATEW)d.data(), wnd, webPortProc, 0);
}
static void changeWebPort() {
    const int port = askWebPort(), old = cfg.webPort;
    if (!port || (port == old && web.port)) return;
    web.stop();
    if (!web.start(wnd, port)) {
        web.start(wnd, old);
        MessageBoxW(wnd, (L"Port " + std::to_wstring(port) + L" is in use by another program.").c_str(), APP, MB_ICONWARNING);
        return;
    }
    cfg.webPort = port;
    cfg.save();
}

static void command(int id) {
    if (id >= ID_PORT && id < ID_PORT + (int)portIds.size()) { connectTo(std::wstring(portIds[id - ID_PORT])); return; }
    if (id >= ID_TRANS && id < ID_TRANS + 5) cfg.transparency = TRANS[id - ID_TRANS];
    else if (id >= ID_OUTLINE && id < ID_OUTLINE + 3) cfg.outline = id - ID_OUTLINE;
    else if (id >= ID_RATE && id < ID_RATE + NRATES) pollMs = cfg.rate = RATES[id - ID_RATE];
    else if (id >= ID_SPAN && id < ID_SPAN + NSPANS) cfg.span = SPANS[id - ID_SPAN];
    else switch (id) {
        case ID_GRAPH: cfg.graph = !cfg.graph; updateTimer(); break;
        case ID_CLEARGRAPH: samples.clear(); break;
        case ID_TOPMOST: cfg.topmost = !cfg.topmost; applyTopmost(); break;
        case ID_CLEAN: cfg.clean = !cfg.clean; applyFrame(); break;
        case ID_TEXTCOLOR: if (!pickColor(cfg.text)) return; break;
        case ID_BACKCOLOR: if (!pickColor(cfg.back)) return; break;
        case ID_GRAPHCOLOR: if (!pickColor(cfg.trace)) return; break;
        case ID_DARK: cfg.text = RGB(120, 255, 180); cfg.back = RGB(14, 17, 22); cfg.trace = RGB(63, 169, 245); break;
        case ID_GREEN: cfg.text = RGB(255, 255, 255); cfg.back = RGB(0, 255, 0); cfg.transparency = 0; break; // for a chroma key
        case ID_LOG: cableLogOn = !cableLogOn; break;
        case ID_DEVICES: MessageBoxW(wnd, DEVICES_TEXT, L"Supported Uni-T devices", MB_OK | MB_ICONINFORMATION); return;
        case ID_REMPOS: cfg.rememberPos = !cfg.rememberPos; break;
        case ID_AUTOCON: cfg.autoConnect = !cfg.autoConnect; break;
        case ID_REMGRAPH: cfg.rememberGraph = !cfg.rememberGraph; break;
        case ID_WEBPORT: changeWebPort(); return;
        case ID_DISCONNECT: link_.close(); KillTimer(wnd, TIMER_SCAN); setState(LINK_OFF); return;
        case ID_EXIT: SendMessageW(wnd, WM_CLOSE, 0, 0); return;
        default: return;
    }
    capturePos();
    cfg.save();
    redraw();
}

// The title bar shows how often the meter really sends, averaged over the last few readings
static void showRate() {
    const size_t n = min(samples.size(), (size_t)9);
    static double last = 0;
    if (n < 4 || now() - last < 1) return;
    last = now();
    const double dt = samples.back().t - samples[samples.size() - n].t;
    if (dt <= 0) return;
    wchar_t b[80];
    swprintf(b, 80, L"%ls - %.1f readings/s", APP, (n - 1) / dt);
    SetWindowTextW(wnd, b);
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

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_READING: {
            std::unique_ptr<Reading> r((Reading*)l);
            if (w == link_.id()) onReading(*r);
            return 0;
        }
        case WM_LINK:
            if (w == link_.id()) setState((LinkState)l);
            return 0;
        case WM_TIMER:
            if (w == TIMER_FRAME) showFrame();
            if (w == TIMER_SCAN) { // first run: connect as soon as the USB cable shows up
                if (!link_.port().empty()) KillTimer(h, TIMER_SCAN);
                else if (!findHidCables().empty()) { KillTimer(h, TIMER_SCAN); connectTo(HID_PORT); }
            }
            return 0;
        case WM_PRESENT: presentPosted = false; if (cfg.clean) presentLayered(); return 0;
        case WM_RENDER: renderJob(*(RenderJob*)l); return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            RECT r;
            GetClientRect(h, &r);
            if (!cfg.clean && r.right > 0 && r.bottom > 0) paint(dc, r.right, r.bottom);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_SIZE: redraw(); return 0;
        case WM_GETMINMAXINFO: ((MINMAXINFO*)l)->ptMinTrackSize = {200, 120}; return 0;
        case WM_INITMENUPOPUP: refreshMenu(); return 0;
        case WM_COMMAND: command(LOWORD(w)); return 0;
        case WM_CONTEXTMENU: {
            POINT p = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (l == -1) { p = {20, 20}; ClientToScreen(h, &p); }
            contextMenu(p.x, p.y);
            return 0;
        }
        case WM_KEYDOWN:
            switch (w) {
                case 'G': command(ID_GRAPH); break;
                case 'T': command(ID_TOPMOST); break;
                case 'C': command(ID_CLEARGRAPH); break;
                case VK_F11: command(ID_CLEAN); break;
                case VK_ESCAPE: if (cfg.clean) command(ID_CLEAN); break;
            }
            return 0;
        case WM_LBUTTONDBLCLK: command(ID_CLEAN); return 0;
        case WM_LBUTTONDOWN: // drag the window from anywhere
            ReleaseCapture();
            SendMessageW(h, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            return 0;
        case WM_NCLBUTTONDBLCLK:
            if (cfg.clean) { command(ID_CLEAN); return 0; }
            break;
        case WM_NCHITTEST:
            if (cfg.clean) { // edges still resize without a frame
                RECT r;
                GetWindowRect(h, &r);
                const int e = 8, x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
                const int cx = x < r.left + e ? 0 : x >= r.right - e ? 2 : 1, cy = y < r.top + e ? 0 : y >= r.bottom - e ? 2 : 1;
                static const int hit[3][3] = {{HTTOPLEFT, HTTOP, HTTOPRIGHT}, {HTLEFT, HTCLIENT, HTRIGHT}, {HTBOTTOMLEFT, HTBOTTOM, HTBOTTOMRIGHT}};
                return hit[cy][cx];
            }
            break;
        case WM_EXITSIZEMOVE: capturePos(); cfg.save(); return 0;
        case WM_ENDSESSION: if (w) { capturePos(); cfg.save(); } return 0;
        case WM_CLOSE: capturePos(); cfg.save(); DestroyWindow(h); return 0;
        case WM_DESTROY: link_.close(); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int show) {
    GdiplusStartupInput gi;
    ULONG_PTR tok;
    GdiplusStartup(&tok, &gi, NULL);
    cfg.load();
    buildMenu();

    WNDCLASSEXW wc = {sizeof wc};
    wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = proc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.lpszClassName = L"UT61EDisplay";
    RegisterClassExW(&wc);

    HDC sdc = GetDC(NULL);
    const int dpi = GetDeviceCaps(sdc, LOGPIXELSX);
    ReleaseDC(NULL, sdc);
    wnd = CreateWindowExW(0, wc.lpszClassName, APP, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                          MulDiv(560, dpi, 96), MulDiv(460, dpi, 96), NULL, menu, inst, NULL);
    if (!wnd) return 1;
    if (cfg.clean) applyFrame();
    if (cfg.w >= 200 && cfg.h >= 120) {
        WINDOWPLACEMENT p = {sizeof p};
        p.showCmd = SW_HIDE;
        p.rcNormalPosition = {cfg.x, cfg.y, cfg.x + cfg.w, cfg.y + cfg.h};
        // Ignore a saved position on a monitor that is no longer there
        if (MonitorFromRect(&p.rcNormalPosition, MONITOR_DEFAULTTONULL)) SetWindowPlacement(wnd, &p);
    }
    if (cfg.topmost) applyTopmost();
    ShowWindow(wnd, show);
    web.start(wnd, cfg.webPort);
    redraw();
    if (cfg.autoConnect) {
        if (!cfg.port.empty()) connectTo(cfg.port);
        else { SetTimer(wnd, TIMER_SCAN, 1000, NULL); PostMessageW(wnd, WM_TIMER, TIMER_SCAN, 0); }
    }

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    GdiplusShutdown(tok);
    return 0;
}
