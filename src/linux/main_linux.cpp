// UT61E Display for Linux: shows live readings of a UNI-T UT61E / UT161E multimeter for streaming.
// GTK3 window drawn with Cairo / Pango; the OBS overlay is served on http://127.0.0.1:6161/ like in the Windows build.
// Without a display (or with --headless) only the overlay server runs.
#include <glib-unix.h>
#include <gtk/gtk.h>
#include <pango/pangocairo.h>
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cwctype>
#include <deque>
#include <mutex>
using std::min; using std::max;
#include "link_linux.h"
#include "web_linux.h"

enum {
    ID_GRAPH = 100, ID_TOPMOST, ID_CLEAN, ID_CLEARGRAPH, ID_TEXTCOLOR, ID_BACKCOLOR, ID_DARK, ID_GREEN,
    ID_REMPOS, ID_AUTOCON, ID_REMGRAPH, ID_DISCONNECT, ID_EXIT, ID_VERSION, ID_LOG, ID_GRAPHCOLOR,
    ID_SPAN = 200, ID_TRANS = 220, ID_OUTLINE = 240
};
static const int SPANS[] = {5, 10, 30, 60, 300, 900};
enum { NSPANS = 6 };
static const wchar_t* const SPAN_NAMES[] = {L"5 seconds", L"10 seconds", L"30 seconds", L"1 minute", L"5 minutes", L"15 minutes"};
static const int TRANS[] = {0, 25, 50, 75, 100};
static const char* const TRANS_NAMES[] = {"0% (solid)", "25%", "50%", "75%", "100% (no background)"};
static const char* const OUTLINE_NAMES[] = {"Off", "Thin", "Thick"};
static const char APP[] = "UT61E Display";

typedef unsigned Rgb; // 0xRRGGBB
static inline int R(Rgb c) { return c >> 16 & 255; }
static inline int G(Rgb c) { return c >> 8 & 255; }
static inline int B(Rgb c) { return c & 255; }
static inline Rgb rgb(int r, int g, int b) { return (Rgb)(r << 16 | g << 8 | b); }

static std::string u8(const std::wstring& w) {
    gchar* s = g_ucs4_to_utf8((const gunichar*)w.c_str(), (glong)w.size(), NULL, NULL, NULL);
    std::string r = s ? s : "";
    g_free(s);
    return r;
}

// ---------- settings ----------
struct Config {
    std::string file, dir, port;
    bool rememberPos = true, autoConnect = true, rememberGraph = true;
    bool graph = true, topmost = false, clean = false;
    int span = 10, x = 0, y = 0, w = 0, h = 0;
    Rgb text = rgb(120, 255, 180), back = rgb(14, 17, 22), trace = rgb(63, 169, 245);
    int transparency = 50, outline = 1, webPort = 6161;
    GKeyFile* kf = g_key_file_new();
    bool warned = false;

    int num(const char* s, const char* k, int d) {
        GError* e = NULL;
        const int v = g_key_file_get_integer(kf, s, k, &e);
        if (e) { g_error_free(e); return d; }
        return v;
    }
    Rgb color(const char* k, Rgb d) {
        gchar* s = g_key_file_get_string(kf, "Display", k, NULL);
        unsigned r, g, b;
        const bool ok = s && sscanf(s, "#%2x%2x%2x", &r, &g, &b) == 3;
        g_free(s);
        return ok ? rgb(r, g, b) : d;
    }
    static std::string hex(Rgb c) { char b[16]; snprintf(b, sizeof b, "#%02X%02X%02X", R(c), G(c), B(c)); return b; }
    void load() {
        dir = std::string(g_get_user_config_dir()) + "/ut61e-display";
        file = dir + "/Uni-T config.ini";
        cableLogPath = dir + "/cable-log.txt";
        g_key_file_load_from_file(kf, file.c_str(), G_KEY_FILE_NONE, NULL);
        gchar* p = g_key_file_get_string(kf, "Connection", "LastPort", NULL);
        port = p ? p : "";
        g_free(p);
        autoConnect = num("Connection", "AutoConnect", 1);
        rememberPos = num("Window", "RememberPosition", 1);
        if (rememberPos) { x = num("Window", "X", 0); y = num("Window", "Y", 0); w = num("Window", "Width", 0); h = num("Window", "Height", 0); }
        topmost = num("Window", "AlwaysOnTop", 0);
        clean = num("Window", "HideFrame", 0);
        rememberGraph = num("Graph", "RememberState", 1);
        if (rememberGraph) graph = num("Graph", "Visible", 1);
        span = num("Graph", "TimeSpan", 10);
        if (std::find(std::begin(SPANS), std::end(SPANS), span) == std::end(SPANS)) span = 10;
        text = color("TextColor", text);
        back = color("BackColor", back);
        trace = color("GraphColor", trace);
        transparency = max(0, min(100, num("Display", "Transparency", 50)));
        outline = max(0, min(2, num("Display", "TextOutline", 1)));
        webPort = num("OBS", "Port", 6161);
        cableLogOn = num("Log", "CableLog", 0) != 0;
    }
    void put(const char* s, const char* k, int v) { g_key_file_set_integer(kf, s, k, v); }
    void put(const char* s, const char* k, const std::string& v) { g_key_file_set_string(kf, s, k, v.c_str()); }
    void save() {
        put("Connection", "LastPort", port);
        put("Connection", "AutoConnect", autoConnect);
        put("Window", "RememberPosition", rememberPos);
        if (rememberPos && w > 0) { put("Window", "X", x); put("Window", "Y", y); put("Window", "Width", w); put("Window", "Height", h); }
        put("Window", "AlwaysOnTop", topmost);
        put("Window", "HideFrame", clean);
        put("Graph", "RememberState", rememberGraph);
        if (rememberGraph) put("Graph", "Visible", graph);
        put("Graph", "TimeSpan", span);
        put("Display", "TextColor", hex(text));
        put("Display", "BackColor", hex(back));
        put("Display", "GraphColor", hex(trace));
        put("Display", "Transparency", transparency);
        put("Display", "TextOutline", outline);
        put("OBS", "Port", webPort);
        put("Log", "CableLog", (int)cableLogOn);
        g_mkdir_with_parents(dir.c_str(), 0700);
        GError* e = NULL;
        if (!g_key_file_save_to_file(kf, file.c_str(), &e)) {
            if (!warned) fprintf(stderr, "Settings can't be saved to %s: %s\n", file.c_str(), e->message);
            warned = true;
            g_error_free(e);
        }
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
static GtkWidget *win = NULL, *area = NULL, *menubar = NULL;
static GMainLoop* loop;
static unsigned frameTimer = 0, scanTimer = 0;

static double now() { return g_get_monotonic_time() / 1e6; }
static Rgb mix(Rgb a, Rgb b, double k) { // solid blend, so chroma keying stays clean
    auto m = [&](int x, int y) { return (int)(x + (y - x) * k); };
    return rgb(m(R(a), R(b)), m(G(a), G(b)), m(B(a), B(b)));
}

// ---------- drawing ----------
struct RectF { float X, Y, Width, Height; };
struct PointF { float X, Y; };
enum { NEAR_ = 0, CENTER_ = 1, FAR_ = 2 };

static void setc(cairo_t* cr, Rgb c, int a = 255) { cairo_set_source_rgba(cr, R(c) / 255., G(c) / 255., B(c) / 255., a / 255.); }
static float outlineWidth(float px) { return cfg.outline ? max(cfg.outline == 1 ? 1.6f : 3.f, px * (cfg.outline == 1 ? 0.10f : 0.20f)) : 0; }
static Rgb contrast(Rgb c) { // outline color: black around light text, white around dark text
    return R(c) * 3 + G(c) * 6 + B(c) > 1100 ? rgb(0, 0, 0) : rgb(255, 255, 255);
}

// Returns the width of the text.
static float label(cairo_t* cr, const std::wstring& s, float px, RectF r, int ha, Rgb c, bool bold = true, bool outline = true) {
    if (px < 4 || s.empty()) return 0;
    PangoLayout* l = pango_cairo_create_layout(cr);
    PangoFontDescription* fd = pango_font_description_new();
    pango_font_description_set_family(fd, "Segoe UI,Noto Sans,DejaVu Sans,Sans");
    pango_font_description_set_weight(fd, bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
    pango_font_description_set_absolute_size(fd, px * PANGO_SCALE);
    pango_layout_set_font_description(l, fd);
    pango_layout_set_text(l, u8(s).c_str(), -1);
    PangoRectangle lg;
    pango_layout_get_extents(l, NULL, &lg);
    const float w = (float)lg.width / PANGO_SCALE, h = (float)lg.height / PANGO_SCALE;
    const float x = ha == NEAR_ ? r.X : ha == FAR_ ? r.X + r.Width - w : r.X + (r.Width - w) / 2, y = r.Y + (r.Height - h) / 2;
    cairo_save(cr);
    cairo_move_to(cr, x, y);
    const float o = outline ? outlineWidth(px) : 0;
    if (o > 0) {
        pango_cairo_layout_path(cr, l);
        setc(cr, contrast(c));
        cairo_set_line_width(cr, o);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        cairo_stroke_preserve(cr);
        setc(cr, c);
        cairo_fill(cr);
    } else {
        setc(cr, c);
        pango_cairo_show_layout(cr, l);
    }
    cairo_restore(cr);
    pango_font_description_free(fd);
    g_object_unref(l);
    return w;
}

static void roundRect(cairo_t* cr, RectF r, float d) {
    d = min(d, min(r.Width, r.Height));
    const float k = d / 2;
    cairo_new_sub_path(cr);
    cairo_arc(cr, r.X + k, r.Y + k, k, M_PI, 1.5 * M_PI);
    cairo_arc(cr, r.X + r.Width - k, r.Y + k, k, 1.5 * M_PI, 2 * M_PI);
    cairo_arc(cr, r.X + r.Width - k, r.Y + r.Height - k, k, 0, 0.5 * M_PI);
    cairo_arc(cr, r.X + k, r.Y + r.Height - k, k, 0.5 * M_PI, M_PI);
    cairo_close_path(cr);
}
// Rounded box: see-through background, solid colored border
static void panel(cairo_t* cr, RectF r, Rgb border, float line) {
    roundRect(cr, r, min(r.Width, r.Height) * 0.16f);
    if (cfg.transparency < 100) {
        setc(cr, cfg.back, 255 - cfg.transparency * 255 / 100);
        cairo_fill_preserve(cr);
    }
    setc(cr, border);
    cairo_set_line_width(cr, line);
    cairo_stroke(cr);
}

// Seven-segment glyph in a cell of w x h. Bits: a b c d e f g = 1 2 4 8 16 32 64
static int segments(wchar_t c) {
    static const int d[] = {63, 6, 91, 79, 102, 109, 125, 7, 127, 111};
    if (c >= L'0' && c <= L'9') return d[c - L'0'];
    return c == L'-' ? 64 : c == L'O' ? 63 : c == L'L' ? 56 : c == L'U' ? 62 : 0;
}
// stroke: only the outline of each segment (drawn before all fills); the color is set by the caller
static void glyph(cairo_t* cr, bool stroke, wchar_t ch, float x, float y, float w, float h) {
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
        cairo_move_to(cr, p[0].X, p[0].Y);
        for (int i = 1; i < 6; i++) cairo_line_to(cr, p[i].X, p[i].Y);
        cairo_close_path(cr);
        if (stroke) cairo_stroke(cr); else cairo_fill(cr);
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
    const std::wstring p = port == HID_PORT ? L"USB cable" : std::wstring(port.begin(), port.end());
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

static void drawReading(cairo_t* cr, RectF r) {
    const float topH = min(r.Height * 0.24f, r.Width * 0.11f);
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
    label(cr, live ? cur.mode : statusText(), live ? px : px * 0.68f, RectF{r.X, r.Y, r.Width, topH}, NEAR_, cfg.text);
    label(cr, flags, px * 0.58f, RectF{r.X, r.Y, r.Width, topH}, FAR_, dim);

    // Digits: sign + 5 cells + decimal point, always the same size so nothing jumps
    RectF a{r.X, r.Y + topH, r.Width, r.Height - topH};
    float h = a.Height * 0.86f, w = h * 0.54f, pitch = w * 1.24f;
    const float need = pitch * 5 + w * 0.62f + w * 0.2f + w * 1.9f; // digits, sign, point, unit
    if (need > a.Width) { float k = a.Width / need; h *= k; w *= k; pitch *= k; }
    const float unitW = w * 1.9f, y = a.Y + (a.Height - h) / 2;
    const float total = pitch * 5 + w * 0.82f + unitW;
    float x = a.X + (a.Width + total) / 2 - unitW; // right edge of the digits
    std::wstring s = live ? cur.text : L"-----";
    const Rgb ink = live ? cfg.text : mix(cfg.back, cfg.text, 0.35);
    const bool neg = live && s[0] == L'-';
    if (neg) s.erase(0, 1);
    const float dot = w * 0.21f, right = x;
    auto digits = [&](bool stroke) {
        x = right;
        for (int i = (int)s.size() - 1; i >= 0; i--) {
            if (s[i] == L'.') { // the point sits in the gap between two digits
                const float dx = x + (pitch - w) / 2 - dot * 0.72f - h * 0.03f, dy = y + h - dot;
                cairo_new_sub_path(cr);
                cairo_arc(cr, dx + dot / 2, dy + dot / 2, dot / 2, 0, 2 * M_PI);
                if (stroke) cairo_stroke(cr); else cairo_fill(cr);
                continue;
            }
            x -= pitch;
            glyph(cr, stroke, s[i], x + (pitch - w) / 2, y, w, h);
        }
        if (neg) glyph(cr, stroke, L'-', x - w * 0.55f, y, w * 0.6f, h);
    };
    if (cfg.outline) { // all outlines first, so none covers a neighboring segment
        setc(cr, contrast(cfg.text));
        cairo_set_line_width(cr, max(2.f, w * (cfg.outline == 1 ? 0.10f : 0.18f)));
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        digits(true);
    }
    setc(cr, ink);
    digits(false);
    if (live)
        label(cr, cur.unit, h * 0.40f, RectF{a.X + (a.Width + total) / 2 - unitW, y + h * 0.42f, unitW * 1.2f, h * 0.62f}, NEAR_, cfg.text);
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
    RectF all{}, plot{};      // the panel's inside, and the area of the line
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
    gv.plot = RectF{r.X, r.Y + px * 2.0f, r.Width - gv.axisW, r.Height - px * 2.0f};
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

static void drawAxes(cairo_t* cr, const GraphView& gv) {
    const RectF r = gv.all, p = gv.plot;
    const float px = gv.px;
    const bool live = have && state == LINK_OK;
    const Rgb white = contrast(cfg.back) == rgb(0, 0, 0) ? rgb(20, 24, 30) : rgb(235, 240, 246), dim = mix(cfg.back, white, cfg.outline ? 0.88 : 0.7);
    const bool small = cfg.outline != 0; // thin letters drown in their outline

    // Title and unit at the top left, time span at the top right
    const RectF head{r.X, r.Y, r.Width, px * 1.7f};
    std::wstring title = have || !samples.empty() ? cur.mode : L"GRAPH";
    for (auto& ch : title) ch = (wchar_t)std::towlower(ch);
    title[0] = (wchar_t)std::towupper(title[0]);
    if (title.size() > 3 && title[2] == L' ') title[1] = (wchar_t)std::towupper(title[1]), title[3] = (wchar_t)std::towupper(title[3]); // "DC Voltage"
    const float tw = label(cr, title, px * 1.25f, head, NEAR_, white, false);
    if (!cur.baseUnit.empty())
        label(cr, cur.baseUnit, px * 1.1f, RectF{r.X + tw + px * 0.5f, head.Y, r.Width, head.Height}, NEAR_, dim, small);
    const int n = (int)(std::find(std::begin(SPANS), std::end(SPANS), cfg.span) - std::begin(SPANS));
    label(cr, SPAN_NAMES[n], px, head, FAR_, dim, small);
    if (!gv.usable()) return;

    // Box with the value scale on its right side
    const RectF box{p.X, p.Y, r.X + r.Width - p.X, p.Height};
    float tagY = -1000;
    std::wstring tag;
    if (live) {
        tag = cur.over ? cur.text : cur.text + L" " + cur.unit;
        if (cur.over) tagY = cur.over > 0 ? gv.top() : gv.bottom();
        else if (!samples.empty() && samples.back().valid) tagY = gv.y(samples.back().v);
    }
    const float tx = p.X + p.Width, th = px * 1.6f;
    if (tagY > -1000) tagY = max(p.Y + th / 2 + 1, min(p.Y + p.Height - th / 2 - 1, tagY)); // keep the tag inside the box
    cairo_set_line_width(cr, 1);
    if (gv.any) {
        const double lo = gv.lo, hi = gv.hi;
        const double want = (hi - lo) / max(2.f, min(6.f, p.Height / (px * 2.2f)));
        const double mag = pow(10, floor(log10(want)));
        const double step = mag * (want / mag <= 1 ? 1 : want / mag <= 2 ? 2 : want / mag <= 5 ? 5 : 10);
        for (double v = ceil(lo / step) * step; v <= hi; v += step) {
            const float y = gv.y(v);
            if (y < p.Y + px * 0.8f || y > p.Y + p.Height - px * 0.8f) continue;
            if ((gv.over && y < gv.top() + px * 1.2f) || (gv.under && y > gv.bottom() - px * 1.2f)) continue;
            setc(cr, white, 45);
            cairo_move_to(cr, p.X + 1, y); cairo_line_to(cr, tx, y); cairo_stroke(cr);
            if (fabs(y - tagY) < px * 1.8f) continue;
            label(cr, si(v, step, cur.baseUnit), px, RectF{tx + px * 0.4f, y - px, gv.axisW, px * 2}, NEAR_, dim, small);
        }
    }
    auto edgeLabel = [&](const wchar_t* s, float y) {
        if (fabs(y - tagY) >= px * 1.8f)
            label(cr, s, px, RectF{tx + px * 0.4f, y - px, gv.axisW, px * 2}, NEAR_, dim, small);
    };
    if (gv.over) edgeLabel(L"OL", gv.top());
    if (gv.under) edgeLabel(cur.baseUnit == L"Hz" ? L"UL" : L"-OL", gv.bottom());
    setc(cr, cfg.trace, 110);
    cairo_move_to(cr, tx, p.Y); cairo_line_to(cr, tx, p.Y + p.Height); cairo_stroke(cr);
    roundRect(cr, box, min(box.Width, box.Height) * 0.14f);
    setc(cr, cfg.trace, 150);
    cairo_stroke(cr);
    if (tagY > -1000) { // the current value
        const RectF t{tx, tagY - th / 2, gv.axisW, th};
        roundRect(cr, t, th * 0.35f);
        setc(cr, cfg.trace);
        cairo_fill(cr);
        const float tpx = min(px, gv.axisW / max((size_t)1, tag.size()) * 1.55f);
        label(cr, tag, tpx, RectF{tx, t.Y, t.Width, th}, CENTER_, contrast(cfg.trace), true, false);
    }
}

static void drawLine(cairo_t* cr, const GraphView& gv) {
    if (!gv.usable()) return;
    const RectF p = gv.plot;
    const double t0 = now() - cfg.span;
    cairo_save(cr);
    roundRect(cr, RectF{p.X, p.Y, gv.all.X + gv.all.Width - p.X, p.Height}, min(gv.all.Width, p.Height) * 0.14f); // follows the rounded corners of the box
    cairo_clip(cr);
    cairo_rectangle(cr, p.X, p.Y, p.Width, p.Height);
    cairo_clip(cr);
    const float line = max(2.f, gv.all.Height * 0.013f);
    std::vector<PointF> pts;
    auto path = [&] {
        cairo_new_path(cr);
        cairo_move_to(cr, pts[0].X, pts[0].Y);
        for (size_t i = 1; i < pts.size(); i++) cairo_line_to(cr, pts[i].X, pts[i].Y);
    };
    auto flush = [&] {
        if (pts.size() > 1) {
            path();
            cairo_line_to(cr, pts.back().X, p.Y + p.Height);
            cairo_line_to(cr, pts.front().X, p.Y + p.Height);
            cairo_close_path(cr);
            setc(cr, cfg.trace, 45);
            cairo_fill(cr);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            if (cfg.outline) {
                path();
                setc(cr, contrast(cfg.trace));
                cairo_set_line_width(cr, line + (cfg.outline == 1 ? 2.f : 4.f));
                cairo_stroke(cr);
            }
            path();
            setc(cr, cfg.trace);
            cairo_set_line_width(cr, line);
            cairo_stroke(cr);
        }
        pts.clear();
    };
    for (size_t i = 0; i < samples.size(); i++) {
        if (i + 1 < samples.size() && samples[i + 1].t < t0) continue;
        if (i && samples[i].t - samples[i - 1].t > 5.5) flush(); // the cable or meter was off
        const int o = place(i);
        if (o == 2) continue;
        pts.push_back(PointF{p.X + (float)((samples[i].t - t0) / cfg.span) * p.Width,
                             o > 0 ? gv.top() : o < 0 ? gv.bottom() : gv.y(samples[i].v)});
    }
    // Hold the newest value up to "now" so the line moves on every frame
    if (!pts.empty() && state == LINK_OK) pts.push_back(PointF{p.X + p.Width, pts.back().Y});
    flush();
    cairo_restore(cr);
}

// ---------- canvases ----------
static unsigned version = 1; // goes up when text, digits, axes or settings change

// One place the overlay is shown: the window, or one of the pages for OBS.
struct Canvas {
    cairo_surface_t *still = NULL, *frame = NULL; // everything but the line; the finished picture (premultiplied ARGB)
    GraphView shown;
    unsigned drawn = 0;
    int w = 0, h = 0;
    // backdrop: 0 transparent, 1 checkerboard (stands for "see-through" in a normal window)
    void render(int nw, int nh, int view, int backdrop) {
        if (!still || w != nw || h != nh) {
            if (still) { cairo_surface_destroy(still); cairo_surface_destroy(frame); }
            still = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w = nw, h = nh);
            frame = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, nw, nh);
            drawn = 0;
        }
        const float line = max(1.5f, min(w, h) * 0.005f), o = line / 2 + 1, gap = max(4.f, min(w, h) * 0.02f);
        const RectF all{o, o, w - 2 * o, h - 2 * o};
        RectF mp = all, gp = all;
        if (view == VIEW_BOTH) {
            mp.Height = min(all.Height * 0.50f, all.Width * 0.44f);
            gp.Y += mp.Height + gap; gp.Height -= mp.Height + gap;
        }
        auto inside = [](RectF r) { const float m = max(5.f, min(r.Width, r.Height) * 0.06f); return RectF{r.X + m * 1.3f, r.Y + m, r.Width - 2.6f * m, r.Height - 2 * m}; };
        GraphView gv;
        bool stale = drawn != version || drawnBackdrop != backdrop;
        if (view & VIEW_GRAPH) {
            gv = graphView(inside(gp));
            if (gv.lo != shown.lo || gv.hi != shown.hi || gv.any != shown.any || gv.over != shown.over || gv.under != shown.under) stale = true;
            shown = gv;
        }
        if (stale) {
            cairo_t* cr = cairo_create(still);
            cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);
            cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
            if (cfg.transparency) cairo_set_source_rgba(cr, 0, 0, 0, 0); else setc(cr, cfg.back);
            cairo_paint(cr);
            cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
            if (backdrop && cfg.transparency) {
                for (int y = 0; y < h; y += 8)
                    for (int x = 0; x < w; x += 8) {
                        if (((x / 8) + (y / 8)) & 1) setc(cr, rgb(92, 96, 102)); else setc(cr, rgb(70, 74, 80));
                        cairo_rectangle(cr, x, y, 8, 8);
                        cairo_fill(cr);
                    }
            }
            if (view & VIEW_METER) { panel(cr, mp, cfg.text, line); drawReading(cr, inside(mp)); }
            if (view & VIEW_GRAPH) { panel(cr, gp, cfg.trace, line); drawAxes(cr, gv); }
            cairo_destroy(cr);
            cairo_surface_flush(still);
            drawn = version; drawnBackdrop = backdrop;
        }
        cairo_surface_flush(still);
        cairo_surface_flush(frame);
        memcpy(cairo_image_surface_get_data(frame), cairo_image_surface_get_data(still), (size_t)cairo_image_surface_get_stride(still) * h);
        cairo_surface_mark_dirty(frame);
        if (view & VIEW_GRAPH) {
            cairo_t* cr = cairo_create(frame);
            cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);
            drawLine(cr, gv);
            cairo_destroy(cr);
        }
        cairo_surface_flush(frame);
    }
    int drawnBackdrop = -1;
};
static Canvas winCanvas, webCanvas[4];

static void renderJob(RenderJob& j) {
    int view = j.view;
    if (view == VIEW_BOTH && !cfg.graph) view = VIEW_METER;
    const bool moving = (view & VIEW_GRAPH) && state == LINK_OK;
    j.version = version;
    if (!moving && j.have == version) return;
    Canvas& c = webCanvas[j.view];
    if (c.frame && view != j.view) c.drawn = 0; // graph was switched off for this page
    c.render(j.w, j.h, view, 0);
    const size_t n = (size_t)j.w * j.h;
    j.rgba.resize(n * 4);
    unsigned char* o = j.rgba.data();
    const unsigned* px = (const unsigned*)cairo_image_surface_get_data(c.frame);
    const int stride = cairo_image_surface_get_stride(c.frame) / 4;
    for (int y = 0; y < j.h; y++)
        for (int x = 0; x < j.w; x++, o += 4) {
            const unsigned p = px[y * stride + x], a = p >> 24;
            unsigned r = p >> 16 & 255, g = p >> 8 & 255, b = p & 255;
            if (a && a < 255) { r = min(255u, (r * 255 + a / 2) / a); g = min(255u, (g * 255 + a / 2) / a); b = min(255u, (b * 255 + a / 2) / a); }
            o[0] = (unsigned char)r; o[1] = (unsigned char)g; o[2] = (unsigned char)b; o[3] = (unsigned char)a;
        }
    j.changed = true;
}

// The web connection threads ask the main thread to render, because Pango is not meant for several threads.
struct WebCall { RenderJob* j; std::mutex m; std::condition_variable cv; bool done = false; };
static void renderOnMain(RenderJob& j) {
    WebCall c;
    c.j = &j;
    g_main_context_invoke(NULL, [](gpointer p) -> gboolean {
        WebCall& c = *(WebCall*)p;
        renderJob(*c.j);
        std::lock_guard<std::mutex> l(c.m);
        c.done = true;
        c.cv.notify_all();
        return G_SOURCE_REMOVE;
    }, &c);
    std::unique_lock<std::mutex> l(c.m);
    c.cv.wait(l, [&] { return c.done; });
}

// ---------- actions ----------
static void showFrame() { if (area) gtk_widget_queue_draw(area); } // the line moved; repaint soon
static void redraw() { version++; showFrame(); }
static gboolean onFrameTimer(gpointer) { showFrame(); return G_SOURCE_CONTINUE; }
static void updateTimer() {
    // ~60 frames per second while the graph moves, otherwise only redraw on new readings
    if (area && cfg.graph && state == LINK_OK) { if (!frameTimer) frameTimer = g_timeout_add(15, onFrameTimer, NULL); }
    else if (frameTimer) { g_source_remove(frameTimer); frameTimer = 0; }
}
static void setState(LinkState s) {
    state = s;
    if (s != LINK_OK) { have = false; if (win) gtk_window_set_title(GTK_WINDOW(win), APP); }
    updateTimer();
    redraw();
}
static void connectTo(const std::string& port) {
    if (port != cfg.port) { cfg.port = port; cfg.save(); }
    samples.clear();
    link_.connect(port);
    setState(LINK_OPENING);
}
static void capturePos() {
    if (!win || !gtk_widget_get_visible(win) || (gdk_window_get_state(gtk_widget_get_window(win)) & GDK_WINDOW_STATE_MAXIMIZED)) return;
    gtk_window_get_position(GTK_WINDOW(win), &cfg.x, &cfg.y);
    gtk_window_get_size(GTK_WINDOW(win), &cfg.w, &cfg.h);
}
static void applyFrame() {
    if (!win) return;
    gtk_window_set_decorated(GTK_WINDOW(win), !cfg.clean);
    if (cfg.clean) gtk_widget_hide(menubar); else gtk_widget_show(menubar);
    redraw();
}
static void applyTopmost() { if (win) gtk_window_set_keep_above(GTK_WINDOW(win), cfg.topmost); }
static bool pickColor(Rgb& c) {
    if (!win) return false;
    GtkWidget* d = gtk_color_chooser_dialog_new("Pick a color", GTK_WINDOW(win));
    GdkRGBA in = {R(c) / 255., G(c) / 255., B(c) / 255., 1};
    gtk_color_chooser_set_use_alpha(GTK_COLOR_CHOOSER(d), FALSE);
    gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(d), &in);
    const bool ok = gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK;
    if (ok) {
        GdkRGBA o;
        gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(d), &o);
        c = rgb((int)lround(o.red * 255), (int)lround(o.green * 255), (int)lround(o.blue * 255));
    }
    gtk_widget_destroy(d);
    return ok;
}

static void command(int id) {
    if (id >= ID_TRANS && id < ID_TRANS + 5) cfg.transparency = TRANS[id - ID_TRANS];
    else if (id >= ID_OUTLINE && id < ID_OUTLINE + 3) cfg.outline = id - ID_OUTLINE;
    else if (id >= ID_SPAN && id < ID_SPAN + NSPANS) cfg.span = SPANS[id - ID_SPAN];
    else switch (id) {
        case ID_GRAPH: cfg.graph = !cfg.graph; updateTimer(); break;
        case ID_CLEARGRAPH: samples.clear(); break;
        case ID_TOPMOST: cfg.topmost = !cfg.topmost; applyTopmost(); break;
        case ID_CLEAN: cfg.clean = !cfg.clean; applyFrame(); break;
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
        case ID_EXIT: capturePos(); cfg.save(); g_main_loop_quit(loop); return;
        case ID_VERSION: {
            GtkWidget* d = gtk_message_dialog_new(GTK_WINDOW(win), GTK_DIALOG_MODAL, GTK_MESSAGE_INFO, GTK_BUTTONS_OK,
                                                  "UT61E Display, version %s\nOBS overlay: http://127.0.0.1:%d/", APP_VERSION, cfg.webPort);
            gtk_dialog_run(GTK_DIALOG(d));
            gtk_widget_destroy(d);
            return;
        }
        default: return;
    }
    capturePos();
    cfg.save();
    redraw();
}

// ---------- menus ----------
struct Item { int id; GtkWidget* w; };
struct MenuSet { GtkWidget* root = NULL; GtkWidget* port = NULL; std::vector<Item> items; };
static MenuSet barMenu, popMenu;
static bool refreshing = false;

static void onActivate(GtkWidget*, gpointer d) { if (!refreshing) command(GPOINTER_TO_INT(d)); }
static void onPortActivate(GtkWidget* w, gpointer) {
    if (!refreshing) connectTo((const char*)g_object_get_data(G_OBJECT(w), "port"));
}
static GtkWidget* addItem(MenuSet& ms, GtkWidget* menu, const char* text, int id, bool check = false) {
    GtkWidget* it = check ? gtk_check_menu_item_new_with_mnemonic(text) : gtk_menu_item_new_with_mnemonic(text);
    g_signal_connect(it, "activate", G_CALLBACK(onActivate), GINT_TO_POINTER(id));
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), it);
    ms.items.push_back({id, it});
    return it;
}
static GtkWidget* addSub(GtkWidget* shell, const char* text) {
    GtkWidget* it = gtk_menu_item_new_with_mnemonic(text);
    GtkWidget* sub = gtk_menu_new();
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(it), sub);
    gtk_menu_shell_append(GTK_MENU_SHELL(shell), it);
    return sub;
}
static void sep(GtkWidget* menu) { gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new()); }

static void refreshMenu(MenuSet& ms) {
    refreshing = true;
    gtk_container_foreach(GTK_CONTAINER(ms.port), [](GtkWidget* w, gpointer) { gtk_widget_destroy(w); }, NULL);
    const std::string active = link_.port();
    auto add = [&](const std::string& id, const std::string& text) {
        GtkWidget* it = gtk_check_menu_item_new_with_label(text.c_str());
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(it), id == active);
        g_object_set_data_full(G_OBJECT(it), "port", g_strdup(id.c_str()), g_free);
        g_signal_connect(it, "activate", G_CALLBACK(onPortActivate), NULL);
        gtk_menu_shell_append(GTK_MENU_SHELL(ms.port), it);
    };
    add(HID_PORT, !findHidCables().empty() ? "UNI-T USB cable" : "UNI-T USB cable (not detected)");
    for (auto& p : listComPorts()) add(p.name, p.name + (p.driver.empty() ? "" : "  (" + p.driver + ")"));
    sep(ms.port);
    GtkWidget* dis = gtk_menu_item_new_with_mnemonic("_Disconnect");
    gtk_widget_set_sensitive(dis, !active.empty());
    g_signal_connect(dis, "activate", G_CALLBACK(onActivate), GINT_TO_POINTER(ID_DISCONNECT));
    gtk_menu_shell_append(GTK_MENU_SHELL(ms.port), dis);
    GtkWidget* ex = gtk_menu_item_new_with_mnemonic("E_xit");
    g_signal_connect(ex, "activate", G_CALLBACK(onActivate), GINT_TO_POINTER(ID_EXIT));
    gtk_menu_shell_append(GTK_MENU_SHELL(ms.port), ex);
    gtk_widget_show_all(ms.port);

    auto check = [&](int id, bool on) {
        for (auto& i : ms.items) if (i.id == id && GTK_IS_CHECK_MENU_ITEM(i.w)) gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(i.w), on);
    };
    check(ID_GRAPH, cfg.graph); check(ID_TOPMOST, cfg.topmost); check(ID_CLEAN, cfg.clean);
    check(ID_REMPOS, cfg.rememberPos); check(ID_LOG, cableLogOn); check(ID_AUTOCON, cfg.autoConnect); check(ID_REMGRAPH, cfg.rememberGraph);
    for (int i = 0; i < 5; i++) check(ID_TRANS + i, cfg.transparency == TRANS[i]);
    for (int i = 0; i < 3; i++) check(ID_OUTLINE + i, cfg.outline == i);
    for (int i = 0; i < NSPANS; i++) check(ID_SPAN + i, cfg.span == SPANS[i]);
    refreshing = false;
}
static void onMenuMap(GtkWidget*, gpointer p) { refreshMenu(*(MenuSet*)p); }

// The same four menus fill the menu bar and the right-click menu
static void buildMenu(MenuSet& ms, GtkWidget* root) {
    ms.root = root;
    ms.port = addSub(root, "_Connection");
    GtkWidget* view = addSub(root, "_View");
    GtkWidget* opt = addSub(root, "_Options");
    GtkWidget* help = addSub(root, "_Help");
    GtkWidget* span = gtk_menu_new();
    GtkWidget* trans = gtk_menu_new();
    GtkWidget* outl = gtk_menu_new();
    auto cascade = [&](GtkWidget* parent, const char* text, GtkWidget* sub) {
        GtkWidget* it = gtk_menu_item_new_with_mnemonic(text);
        gtk_menu_item_set_submenu(GTK_MENU_ITEM(it), sub);
        gtk_menu_shell_append(GTK_MENU_SHELL(parent), it);
    };
    for (int i = 0; i < NSPANS; i++) addItem(ms, span, u8(SPAN_NAMES[i]).c_str(), ID_SPAN + i, true);
    for (int i = 0; i < 5; i++) addItem(ms, trans, TRANS_NAMES[i], ID_TRANS + i, true);
    for (int i = 0; i < 3; i++) addItem(ms, outl, OUTLINE_NAMES[i], ID_OUTLINE + i, true);
    addItem(ms, view, "Show _graph  (G)", ID_GRAPH, true);
    cascade(view, "Graph time _span", span);
    addItem(ms, view, "_Clear graph  (C)", ID_CLEARGRAPH);
    sep(view);
    addItem(ms, view, "_Hide title bar and menu  (F11)", ID_CLEAN, true);
    addItem(ms, view, "Always on _top  (T)", ID_TOPMOST, true);
    sep(view);
    cascade(view, "Background trans_parency", trans);
    cascade(view, "Text _outline", outl);
    addItem(ms, view, "Te_xt color...", ID_TEXTCOLOR);
    addItem(ms, view, "_Background color...", ID_BACKCOLOR);
    addItem(ms, view, "G_raph color...", ID_GRAPHCOLOR);
    addItem(ms, view, "_Dark colors", ID_DARK);
    addItem(ms, view, "Gr_een screen colors", ID_GREEN);
    addItem(ms, opt, "Remember window _position", ID_REMPOS, true);
    addItem(ms, opt, "_Auto-connect to last port", ID_AUTOCON, true);
    addItem(ms, opt, "Remember _graph on/off", ID_REMGRAPH, true);
    addItem(ms, help, ("UT61E Display, version " APP_VERSION), ID_VERSION);
    sep(help);
    addItem(ms, help, "Write cable-log.txt when the cable has _problems", ID_LOG, true);
    gtk_widget_show_all(root);
    for (GtkWidget* m : {ms.port, view, opt, help}) g_signal_connect(m, "map", G_CALLBACK(onMenuMap), &ms);
    refreshMenu(ms);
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
    char b[80];
    snprintf(b, sizeof b, "%s - %.1f readings/s", APP, (n - 1) / dt);
    gtk_window_set_title(GTK_WINDOW(win), b);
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

struct LinkEvent { int id; bool isReading; Reading r; LinkState s; };
static void postLinkEvent(LinkEvent* e) {
    g_idle_add([](gpointer p) -> gboolean {
        std::unique_ptr<LinkEvent> e((LinkEvent*)p);
        if (e->id != link_.id()) return G_SOURCE_REMOVE;
        if (e->isReading) onReading(e->r); else setState(e->s);
        return G_SOURCE_REMOVE;
    }, e);
}

static gboolean scanForCable(gpointer) { // first run: connect as soon as the USB cable shows up
    if (!link_.port().empty()) { scanTimer = 0; return G_SOURCE_REMOVE; }
    if (!findHidCables().empty()) { scanTimer = 0; connectTo(HID_PORT); return G_SOURCE_REMOVE; }
    return G_SOURCE_CONTINUE;
}

// ---------- window ----------
static gboolean onDraw(GtkWidget* w, cairo_t* cr, gpointer) {
    const int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
    if (W <= 0 || H <= 0) return TRUE;
    winCanvas.render(W, H, cfg.graph ? VIEW_BOTH : VIEW_METER, cfg.clean ? 0 : 1);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_surface(cr, winCanvas.frame, 0, 0);
    cairo_paint(cr);
    return TRUE;
}

static GdkWindowEdge edgeAt(double x, double y, bool& hit) {
    const int e = 8, W = gtk_widget_get_allocated_width(area), H = gtk_widget_get_allocated_height(area);
    const int cx = x < e ? 0 : x >= W - e ? 2 : 1, cy = y < e ? 0 : y >= H - e ? 2 : 1;
    static const GdkWindowEdge edge[3][3] = {
        {GDK_WINDOW_EDGE_NORTH_WEST, GDK_WINDOW_EDGE_NORTH, GDK_WINDOW_EDGE_NORTH_EAST},
        {GDK_WINDOW_EDGE_WEST, GDK_WINDOW_EDGE_NORTH, GDK_WINDOW_EDGE_EAST},
        {GDK_WINDOW_EDGE_SOUTH_WEST, GDK_WINDOW_EDGE_SOUTH, GDK_WINDOW_EDGE_SOUTH_EAST}};
    hit = cfg.clean && !(cx == 1 && cy == 1);
    return edge[cy][cx];
}
static struct { bool down = false, resize = false; double x = 0, y = 0; GdkWindowEdge edge = GDK_WINDOW_EDGE_NORTH; } press;

static gboolean onButton(GtkWidget*, GdkEventButton* e, gpointer) {
    if (e->button == 3 && e->type == GDK_BUTTON_PRESS) { gtk_menu_popup_at_pointer(GTK_MENU(popMenu.root), (GdkEvent*)e); return TRUE; }
    if (e->button != 1) return FALSE;
    if (e->type == GDK_2BUTTON_PRESS) { press.down = false; command(ID_CLEAN); return TRUE; }
    if (e->type == GDK_BUTTON_PRESS) {
        press.down = true; press.x = e->x_root; press.y = e->y_root;
        bool hit;
        press.edge = edgeAt(e->x, e->y, hit);
        press.resize = hit;
    }
    return TRUE;
}
static gboolean onRelease(GtkWidget*, GdkEventButton*, gpointer) { press.down = false; return TRUE; }
static gboolean onMotion(GtkWidget*, GdkEventMotion* e, gpointer) { // drag the window from anywhere
    if (!press.down || (fabs(e->x_root - press.x) < 4 && fabs(e->y_root - press.y) < 4)) return TRUE;
    press.down = false;
    if (press.resize) gtk_window_begin_resize_drag(GTK_WINDOW(win), press.edge, 1, (int)press.x, (int)press.y, e->time);
    else gtk_window_begin_move_drag(GTK_WINDOW(win), 1, (int)press.x, (int)press.y, e->time);
    return TRUE;
}
static gboolean onKey(GtkWidget*, GdkEventKey* e, gpointer) {
    if (e->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK)) return FALSE;
    switch (e->keyval) {
        case GDK_KEY_g: case GDK_KEY_G: command(ID_GRAPH); return TRUE;
        case GDK_KEY_t: case GDK_KEY_T: command(ID_TOPMOST); return TRUE;
        case GDK_KEY_c: case GDK_KEY_C: command(ID_CLEARGRAPH); return TRUE;
        case GDK_KEY_F11: command(ID_CLEAN); return TRUE;
        case GDK_KEY_Escape: if (cfg.clean) command(ID_CLEAN); return TRUE;
    }
    return FALSE;
}
static gboolean onDelete(GtkWidget*, GdkEvent*, gpointer) { capturePos(); cfg.save(); g_main_loop_quit(loop); return FALSE; }
static gboolean onConfigure(GtkWidget*, GdkEvent*, gpointer) { capturePos(); return FALSE; }

static void createWindow() {
    win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(win), APP);
    gtk_window_set_default_size(GTK_WINDOW(win), cfg.w >= 200 && cfg.h >= 120 ? cfg.w : 560, cfg.w >= 200 && cfg.h >= 120 ? cfg.h : 460);
    gtk_widget_set_size_request(win, 200, 120);
    gtk_widget_set_app_paintable(win, TRUE);
    if (GdkVisual* v = gdk_screen_get_rgba_visual(gtk_widget_get_screen(win))) gtk_widget_set_visual(win, v); // see-through window
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    menubar = gtk_menu_bar_new();
    area = gtk_drawing_area_new();
    gtk_widget_add_events(area, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_BUTTON1_MOTION_MASK);
    gtk_box_pack_start(GTK_BOX(box), menubar, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), area, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(win), box);
    buildMenu(barMenu, menubar);
    buildMenu(popMenu, gtk_menu_new());
    g_signal_connect(area, "draw", G_CALLBACK(onDraw), NULL);
    g_signal_connect(area, "button-press-event", G_CALLBACK(onButton), NULL);
    g_signal_connect(area, "button-release-event", G_CALLBACK(onRelease), NULL);
    g_signal_connect(area, "motion-notify-event", G_CALLBACK(onMotion), NULL);
    g_signal_connect(win, "key-press-event", G_CALLBACK(onKey), NULL);
    g_signal_connect(win, "delete-event", G_CALLBACK(onDelete), NULL);
    g_signal_connect(win, "configure-event", G_CALLBACK(onConfigure), NULL);
    if (cfg.w >= 200 && cfg.h >= 120 && (cfg.x || cfg.y)) gtk_window_move(GTK_WINDOW(win), cfg.x, cfg.y);
    gtk_widget_show_all(win);
    applyFrame();
    applyTopmost();
}

int main(int argc, char** argv) {
    bool headless = false;
    std::string connect;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--headless") headless = true;
        else if (a == "--connect" && i + 1 < argc) connect = argv[++i];
        else {
            printf("UT61E Display %s\n  --headless        no window, only the OBS overlay server\n"
                   "  --connect PORT    connect to PORT (a device such as /dev/ttyUSB0, or %s) instead of the saved one\n",
                   APP_VERSION, HID_PORT);
            return a == "--help" || a == "-h" ? 0 : 1;
        }
    }
    const bool gui = !headless && gtk_init_check(&argc, &argv);
    if (!headless && !gui) fprintf(stderr, "No display available, running without a window.\n");
    cfg.load();
    loop = g_main_loop_new(NULL, FALSE);
    g_unix_signal_add(SIGINT, [](gpointer) -> gboolean { g_main_loop_quit(loop); return G_SOURCE_REMOVE; }, NULL);
    g_unix_signal_add(SIGTERM, [](gpointer) -> gboolean { g_main_loop_quit(loop); return G_SOURCE_REMOVE; }, NULL);

    link_.onReading = [](int id, const Reading& r) { postLinkEvent(new LinkEvent{id, true, r, LINK_OK}); };
    link_.onState = [](int id, LinkState s) { postLinkEvent(new LinkEvent{id, false, Reading(), s}); };

    if (gui) createWindow();
    if (!web.start(cfg.webPort, renderOnMain)) fprintf(stderr, "Port %d for the OBS overlay is in use.\n", cfg.webPort);
    else printf("OBS overlay: http://127.0.0.1:%d/  (/meter and /graph show one panel)\n", cfg.webPort);
    redraw();
    if (!connect.empty()) connectTo(connect);
    else if (cfg.autoConnect) {
        if (!cfg.port.empty()) connectTo(cfg.port);
        else { scanTimer = g_timeout_add(1000, scanForCable, NULL); scanForCable(NULL); }
    }
    g_main_loop_run(loop);
    link_.shutdown();
    return 0;
}
