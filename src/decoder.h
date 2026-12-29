// UT61E (Cyrustek ES51922) packet decoder. No Windows dependencies.
// The meter sends 14 bytes per reading: 12 data bytes, CR, LF.
// range, 5 digits, function, status, option1..option4
#pragma once
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

struct Reading {
    std::wstring mode;      // "DC VOLTAGE", "RESISTANCE", ...
    std::wstring text;      // as on the meter: "-12.345", "OL", "UL"
    std::wstring unit;      // display unit, e.g. L"k\u03A9"
    std::wstring baseUnit;  // unit without prefix, used by the graph
    double value = 0;       // in base units
    bool valid = false;     // false for OL / UL
    int over = 0;           // off the scale: 1 above, -1 below
    bool autoRange = false, hold = false, rel = false, maxHold = false,
         minHold = false, peakMax = false, peakMin = false, lpf = false,
         lowBattery = false;
};

namespace es51922 {
struct Range { int decimals; int exp10; const wchar_t* unit; }; // decimals < 0: not a range

inline bool decode(const unsigned char* p, Reading& r) {
    for (int i = 0; i < 12; i++)
        if (p[i] < 0x30 || p[i] > 0x3F) return false;
    for (int i = 1; i <= 5; i++)
        if (p[i] > '9') return false;
    if (p[0] > '7') return false;

    static const Range NONE = {-1, 0, L""};
    static const Range V[8]  = {{4,0,L"V"},{3,0,L"V"},{2,0,L"V"},{1,0,L"V"},{2,-3,L"mV"},NONE,NONE,NONE};
    static const Range UA[8] = {{2,-6,L"\u00B5A"},{1,-6,L"\u00B5A"},NONE,NONE,NONE,NONE,NONE,NONE};
    static const Range MA[8] = {{3,-3,L"mA"},{2,-3,L"mA"},NONE,NONE,NONE,NONE,NONE,NONE};
    static const Range A[8]  = {{3,0,L"A"},NONE,NONE,NONE,NONE,NONE,NONE,NONE};
    static const Range AM[8] = {{4,0,L"A"},{3,0,L"A"},{2,0,L"A"},{1,0,L"A"},{0,0,L"A"},NONE,NONE,NONE};
    static const Range O[8]  = {{2,0,L"\u03A9"},{4,3,L"k\u03A9"},{3,3,L"k\u03A9"},{2,3,L"k\u03A9"},
                                {4,6,L"M\u03A9"},{3,6,L"M\u03A9"},{2,6,L"M\u03A9"},NONE};
    static const Range F[8]  = {{2,0,L"Hz"},{1,0,L"Hz"},NONE,{3,3,L"kHz"},{2,3,L"kHz"},
                                {4,6,L"MHz"},{3,6,L"MHz"},{2,6,L"MHz"}};
    static const Range C[8]  = {{3,-9,L"nF"},{2,-9,L"nF"},{4,-6,L"\u00B5F"},{3,-6,L"\u00B5F"},
                                {2,-6,L"\u00B5F"},{4,-3,L"mF"},{3,-3,L"mF"},{2,-3,L"mF"}};
    static const Range D[8]  = {{4,0,L"V"},NONE,NONE,NONE,NONE,NONE,NONE,NONE};
    static const Range B[8]  = {{2,0,L"\u03A9"},NONE,NONE,NONE,NONE,NONE,NONE,NONE};
    static const Range DUTY  = {1, 0, L"%"};

    const int fn = p[6], st = p[7], o1 = p[8], o2 = p[9], o3 = p[10], o4 = p[11];
    const bool judge = st & 8, neg = st & 4, ol = st & 1, ul = o2 & 8;
    const bool dc = o3 & 8, ac = o3 & 4, vahz = o3 & 1;
    if (dc && ac) return false;

    r = Reading();
    const std::wstring acdc = dc ? L"DC " : ac ? L"AC " : L"";
    const int ri = p[0] - '0';
    Range g = NONE;
    if (fn == 0x32 || (vahz && (fn == 0x3B || fn == 0x3D || fn == 0x3F || fn == 0x30 || fn == 0x39))) {
        // Hz/% pressed: the function byte still names the dial position
        if (judge) { r.mode = L"DUTY CYCLE"; r.baseUnit = L"%";  g = DUTY; }
        else       { r.mode = L"FREQUENCY";  r.baseUnit = L"Hz"; g = F[ri]; }
    } else switch (fn) {
        case 0x3B: r.mode = acdc + L"VOLTAGE"; r.baseUnit = L"V"; g = V[ri];  break;
        case 0x3D: r.mode = acdc + L"CURRENT"; r.baseUnit = L"A"; g = UA[ri]; break;
        case 0x3F: r.mode = acdc + L"CURRENT"; r.baseUnit = L"A"; g = MA[ri]; break;
        case 0x30: r.mode = acdc + L"CURRENT"; r.baseUnit = L"A"; g = A[ri];  break;
        case 0x39: r.mode = acdc + L"CURRENT"; r.baseUnit = L"A"; g = AM[ri]; break;
        case 0x33: r.mode = L"RESISTANCE";  r.baseUnit = L"\u03A9"; g = O[ri]; break;
        case 0x35: r.mode = L"CONTINUITY";  r.baseUnit = L"\u03A9"; g = B[ri]; break;
        case 0x31: r.mode = L"DIODE";       r.baseUnit = L"V"; g = D[ri]; break;
        case 0x36: r.mode = L"CAPACITANCE"; r.baseUnit = L"F"; g = C[ri]; break;
        default: return false;
    }
    if (g.decimals < 0) return false;

    r.unit = g.unit;
    r.lowBattery = st & 2;
    r.maxHold = o1 & 8;  r.minHold = o1 & 4;  r.rel = o1 & 2;
    r.peakMax = o2 & 4;  r.peakMin = o2 & 2;
    r.autoRange = o3 & 2;
    r.hold = o4 & 2;     r.lpf = o4 & 1;

    if (ol) { r.text = L"OL"; r.over = neg ? -1 : 1; return true; }
    if (ul) { r.text = L"UL"; r.over = -1; return true; }

    int n = 0;
    std::wstring s;
    for (int i = 1; i <= 5; i++) { n = n * 10 + (p[i] - '0'); s += (wchar_t)p[i]; }
    if (g.decimals) s.insert(s.size() - g.decimals, L".");
    while (s.size() > 1 && s[0] == L'0' && s[1] != L'.') s.erase(0, 1);
    r.text = (neg ? L"-" : L"") + s;
    r.value = (neg ? -n : n) * std::pow(10.0, g.exp10 - g.decimals);
    r.valid = true;
    return true;
}

// Newer UNI-T protocol (UT61E+ family): AB CD 10, mode, range, 7 display characters, 2 bar graph bytes,
// 3 flag bytes, 16-bit sum of everything before it. Kept as a fallback for meters that use it.
inline bool decodePlus(const unsigned char* p, Reading& r) {
    if (p[0] != 0xAB || p[1] != 0xCD || p[2] != 0x10) return false;
    int sum = 0;
    for (int i = 0; i < 17; i++) sum += p[i];
    if (sum != p[17] * 256 + p[18]) return false;
    static const struct { const wchar_t *mode, *unit; int exp; const wchar_t* base; } M[] = {
        {L"AC VOLTAGE", L"V", 0, L"V"}, {L"AC VOLTAGE", L"mV", -3, L"V"}, {L"DC VOLTAGE", L"V", 0, L"V"},
        {L"DC VOLTAGE", L"mV", -3, L"V"}, {L"FREQUENCY", L"", 0, L"Hz"}, {L"DUTY CYCLE", L"%", 0, L"%"},
        {L"RESISTANCE", L"", 0, L"\u03A9"}, {L"CONTINUITY", L"\u03A9", 0, L"\u03A9"}, {L"DIODE", L"V", 0, L"V"},
        {L"CAPACITANCE", L"", 0, L"F"}, {L"TEMPERATURE", L"\u00B0C", 0, L"\u00B0C"}, {L"TEMPERATURE", L"\u00B0F", 0, L"\u00B0F"},
        {L"DC CURRENT", L"\u00B5A", -6, L"A"}, {L"AC CURRENT", L"\u00B5A", -6, L"A"}, {L"DC CURRENT", L"mA", -3, L"A"},
        {L"AC CURRENT", L"mA", -3, L"A"}, {L"DC CURRENT", L"A", 0, L"A"}, {L"AC CURRENT", L"A", 0, L"A"}};
    struct U { const wchar_t* u; int exp; };
    static const U O[] = {{L"\u03A9",0},{L"k\u03A9",3},{L"k\u03A9",3},{L"k\u03A9",3},{L"M\u03A9",6},{L"M\u03A9",6},{L"M\u03A9",6},{L"M\u03A9",6}};
    static const U F[] = {{L"Hz",0},{L"Hz",0},{L"kHz",3},{L"kHz",3},{L"kHz",3},{L"MHz",6},{L"MHz",6},{L"MHz",6}};
    static const U C[] = {{L"nF",-9},{L"nF",-9},{L"\u00B5F",-6},{L"\u00B5F",-6},{L"\u00B5F",-6},{L"mF",-3},{L"mF",-3},{L"mF",-3}};
    const int m = p[3], g = p[4] & 7;
    if (m >= (int)(sizeof M / sizeof *M)) return false;
    r = Reading();
    r.mode = M[m].mode; r.unit = M[m].unit; r.baseUnit = M[m].base;
    int e = M[m].exp;
    const U* t = m == 4 ? F : m == 6 ? O : m == 9 ? C : nullptr;
    if (t) { r.unit = t[g].u; e = t[g].exp; }
    std::string s;
    for (int i = 5; i < 12; i++) if (p[i] != ' ') s += (char)p[i];
    r.maxHold = p[14] & 8; r.minHold = p[14] & 4; r.hold = p[14] & 2; r.rel = p[14] & 1;
    r.autoRange = !(p[15] & 4); r.lowBattery = p[15] & 2;
    r.peakMax = p[16] & 4; r.peakMin = p[16] & 2;
    if (s.find('L') != s.npos) { r.text = L"OL"; r.over = s[0] == '-' ? -1 : 1; return true; }
    char* end;
    const double v = std::strtod(s.c_str(), &end);
    if (s.empty() || *end || s.find_first_not_of("-0123456789.") != s.npos) return false;
    r.text.assign(s.begin(), s.end());
    r.value = v * std::pow(10.0, e);
    return r.valid = true;
}

// Finds packets in a byte stream; tolerates starting mid-packet and lost bytes.
class Framer {
    unsigned char buf[19]; // the most recent raw bytes, newest last
    int n = 0;
public:
    bool plus = false;     // the last packet used the newer protocol
    // Returns true when `out` holds a new reading.
    bool push(unsigned char b, Reading& out) {
        memmove(buf, buf + 1, 18);
        buf[18] = b;
        if (n < 19) n++;
        if (n == 19 && decodePlus(buf, out)) { n = 0; return plus = true; }
        if (n < 14 || (b & 0x7F) != '\n' || (buf[17] & 0x7F) != '\r') return false;
        unsigned char p[12]; // some cables pass the parity bit through
        for (int i = 0; i < 12; i++) p[i] = buf[5 + i] & 0x7F;
        if (!decode(p, out)) return false;
        n = 0; plus = false;
        return true;
    }
};
}
