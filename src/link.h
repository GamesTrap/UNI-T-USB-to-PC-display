// Background reader: serial (COM) port or the UNI-T USB HID cable.
// Posts WM_READING (Reading*) and WM_LINK (LinkState) to the window; wParam is the link id.
#pragma once
#include <windows.h>
#include <cfgmgr32.h>
extern "C" {
#include <hidsdi.h>
}
#include <atomic>
#include <memory>
#include <string>
#include <vector>
#include "decoder.h"

#define APP_VERSION "1.4"

enum { WM_READING = WM_APP + 1, WM_LINK };
enum LinkState { LINK_OFF, LINK_OPENING, LINK_NOT_FOUND, LINK_BUSY, LINK_WAITING, LINK_UNREADABLE, LINK_OK };

static const wchar_t HID_PORT[] = L"USB-HID"; // name used in the settings file for the USB cable

enum CableType { CH9325, CP2110, CH9329 };
struct HidCable { std::wstring path; CableType type; };

inline std::vector<HidCable> findHidCables() {
    std::vector<HidCable> out;
    GUID g;
    HidD_GetHidGuid(&g);
    ULONG len = 0;
    if (CM_Get_Device_Interface_List_SizeW(&len, &g, NULL, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS || len < 2)
        return out;
    std::vector<wchar_t> buf(len + 1);
    if (CM_Get_Device_Interface_ListW(&g, NULL, buf.data(), len, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS)
        return out;
    for (const wchar_t* p = buf.data(); *p; p += wcslen(p) + 1) {
        std::wstring s(p);
        CharLowerBuffW(&s[0], (DWORD)s.size());
        bool wch = s.find(L"vid_1a86&pid_e008") != s.npos || s.find(L"vid_04fa&pid_2490") != s.npos;
        if (wch) out.push_back({p, CH9325});
        else if (s.find(L"vid_10c4&pid_ea80") != s.npos) out.push_back({p, CP2110});
        else if (s.find(L"vid_1a86&pid_e429") != s.npos) out.push_back({p, CH9329});
    }
    return out;
}

// Written next to the program when a cable is found but gives no readings, if switched on in the Help menu.
static std::atomic<bool> cableLogOn{false};
// Time between requests to a meter that has to be asked (UT161E, UT61E+); the plain UT61E sends at its own pace
inline std::atomic<DWORD> pollMs{300};
inline void writeCableLog(const std::string& text) {
    std::vector<wchar_t> p(32768);
    GetModuleFileNameW(NULL, p.data(), (DWORD)p.size());
    std::wstring f = p.data();
    f = f.substr(0, f.find_last_of(L'\\') + 1) + L"cable-log.txt";
    HANDLE h = CreateFileW(f.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD n;
    WriteFile(h, text.data(), (DWORD)text.size(), &n, NULL);
    CloseHandle(h);
}
inline std::string hexLine(const BYTE* p, DWORD n) {
    static const char d[] = "0123456789ABCDEF";
    std::string s;
    for (DWORD i = 0; i < n; i++) { s += d[p[i] >> 4]; s += d[p[i] & 15]; s += ' '; }
    return s + "\r\n";
}

struct ComPort { std::wstring name, driver; };
inline std::vector<ComPort> listComPorts() {
    std::vector<ComPort> v;
    HKEY k;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DEVICEMAP\\SERIALCOMM", 0, KEY_READ, &k)) return v;
    for (DWORD i = 0;; i++) {
        wchar_t n[256], d[64] = {};
        DWORD nl = 256, dl = sizeof d - 2, t;
        if (RegEnumValueW(k, i, n, &nl, NULL, &t, (BYTE*)d, &dl)) break;
        const wchar_t* b = wcsrchr(n, L'\\');
        if (t == REG_SZ) v.push_back({d, b ? b + 1 : n});
    }
    RegCloseKey(k);
    return v;
}

class Link {
    struct State {
        HWND wnd; WPARAM id; std::wstring port; HANDLE stop;
        ~State() { CloseHandle(stop); }
        bool stopped(DWORD ms) { return WaitForSingleObject(stop, ms) == WAIT_OBJECT_0; }
    };
    std::shared_ptr<State> st;
    WPARAM nextId = 0;

    static void report(State& s, LinkState l) { PostMessageW(s.wnd, WM_LINK, s.id, l); }

    // Tracks what has arrived and tells the window when the meter goes quiet.
    struct Sink {
        State& s; es51922::Framer f; DWORD last = GetTickCount(), start = last, lastByte = last; LinkState shown = LINK_OPENING;
        std::string info, log; int logged = 0; bool saved = false;
        Sink(State& st) : s(st) {}
        void raw(const BYTE* p, DWORD n) { // keep the first reports for the log
            if (logged >= 200) return;
            logged++;
            log += std::to_string(GetTickCount() - start) + " ms: " + hexLine(p, n);
        }
        void bytes(const BYTE* p, DWORD n) {
            if (n) lastByte = GetTickCount();
            for (DWORD i = 0; i < n; i++) {
                Reading r;
                if (!f.push(p[i], r)) continue;
                last = GetTickCount();
                if (shown != LINK_OK) report(s, shown = LINK_OK);
                Reading* h = new Reading(r);
                if (!PostMessageW(s.wnd, WM_READING, s.id, (LPARAM)h)) delete h;
            }
        }
        void tick() {
            const DWORD t = GetTickCount();
            if (t - last <= 5000) return; // some capacitance readings take seconds
            const LinkState now = t - lastByte < 1500 ? LINK_UNREADABLE : LINK_WAITING;
            if (shown != now) report(s, shown = now);
            if (cableLogOn && !saved && t - start > 8000 && !info.empty()) { saved = true; writeCableLog(info + log); }
        }
    };

    static LinkState openError() {
        DWORD e = GetLastError();
        return e == ERROR_ACCESS_DENIED || e == ERROR_SHARING_VIOLATION ? LINK_BUSY : LINK_NOT_FOUND;
    }

    static LinkState runCom(State& s) {
        HANDLE h = CreateFileW((L"\\\\.\\" + s.port).c_str(), GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) return openError();
        DCB d = {};
        d.DCBlength = sizeof d;
        GetCommState(h, &d);
        d.BaudRate = 19200; d.ByteSize = 7; d.Parity = ODDPARITY; d.StopBits = ONESTOPBIT;
        d.fBinary = TRUE; d.fParity = FALSE; d.fErrorChar = FALSE; d.fNull = FALSE; d.fAbortOnError = FALSE;
        d.fOutxCtsFlow = d.fOutxDsrFlow = d.fDsrSensitivity = d.fOutX = d.fInX = FALSE;
        d.fDtrControl = DTR_CONTROL_ENABLE;   // the cable is powered from DTR high / RTS low
        d.fRtsControl = RTS_CONTROL_DISABLE;
        SetCommState(h, &d);
        EscapeCommFunction(h, SETDTR);
        EscapeCommFunction(h, CLRRTS);
        COMMTIMEOUTS t = {MAXDWORD, MAXDWORD, 100, 0, 0}; // return at once when data is there
        SetCommTimeouts(h, &t);
        PurgeComm(h, PURGE_RXCLEAR);
        Sink sink(s);
        while (!s.stopped(0)) {
            BYTE b[64];
            DWORD n = 0, err;
            COMSTAT cs;
            if (!ReadFile(h, b, sizeof b, &n, NULL)) break;
            if (!n && !ClearCommError(h, &err, &cs)) break; // unplugged USB adapter
            if (!n && s.stopped(5)) break;
            sink.bytes(b, n);
            sink.tick();
        }
        CloseHandle(h);
        return LINK_NOT_FOUND;
    }

    static bool feature(HANDLE h, USHORT capLen, const BYTE* p, ULONG n) {
        std::vector<BYTE> b(p, p + n);
        if (b.size() < capLen) b.resize(capLen); // Windows wants the full report length
        return HidD_SetFeature(h, b.data(), (ULONG)b.size());
    }

    static HANDLE openHid(const HidCable& c, HIDP_CAPS& caps) {
        HANDLE h = CreateFileW(c.path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
        if (h == INVALID_HANDLE_VALUE) return h;
        PHIDP_PREPARSED_DATA pp;
        if (HidD_GetPreparsedData(h, &pp)) { HidP_GetCaps(pp, &caps); HidD_FreePreparsedData(pp); }
        return h;
    }

    // Asks a newer-protocol meter (UT61E+, UT161E) for a reading. The plain UT61E sends by itself and ignores this.
    // CH9329: id 0, count, data. CP2110: the report id is the byte count.
    static void pollPlus(HANDLE h, USHORT len, CableType type) {
        std::vector<BYTE> b(max((int)len, 65));
        const BYTE q9329[] = {0, 6, 0xAB, 0xCD, 0x03, 0x5E, 0x01, 0xD9}, q2110[] = {6, 0xAB, 0xCD, 0x03, 0x5E, 0x01, 0xD9};
        if (type == CP2110) std::copy(q2110, q2110 + sizeof q2110, b.begin());
        else std::copy(q9329, q9329 + sizeof q9329, b.begin());
        OVERLAPPED ov = {};
        ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        DWORD n;
        if (!WriteFile(h, b.data(), (DWORD)b.size(), NULL, &ov) && GetLastError() == ERROR_IO_PENDING) {
            if (WaitForSingleObject(ov.hEvent, 300) != WAIT_OBJECT_0) CancelIoEx(h, &ov);
            GetOverlappedResult(h, &ov, &n, TRUE);
        }
        CloseHandle(ov.hEvent);
    }

    static LinkState runHid(State& s) {
        HIDP_CAPS caps = {};
        HidCable c;
        HANDLE h = INVALID_HANDLE_VALUE;
        LinkState err = LINK_NOT_FOUND;
        for (auto& k : findHidCables()) {
            caps = HIDP_CAPS();
            h = openHid(k, caps);
            if (h == INVALID_HANDLE_VALUE) { err = openError(); continue; }
            if (k.type != CH9329 || caps.UsagePage >= 0xFF00) { c = k; break; }
            CloseHandle(h); // a keyboard or mouse interface of the same chip
            h = INVALID_HANDLE_VALUE;
        }
        if (h == INVALID_HANDLE_VALUE) return err;

        bool ok = true;
        // The CP2110 is also used by the UT61E+ / UT161E, which talk 9600 baud 8N1 and only answer polls.
        // Start with the UT61E settings and switch to those if nothing readable arrives.
        bool plusSerial = false;
        const BYTE cfgEs[] = {0x50, 0, 0, 0x4B, 0, 2, 0, 2, 0};   // 19200, odd, no flow, 7 bits, 1 stop
        const BYTE cfgPlus[] = {0x50, 0, 0, 0x25, 0x80, 0, 0, 3, 0}; // 9600, no parity, no flow, 8 bits, 1 stop
        if (c.type == CP2110) {
            const BYTE en[] = {0x41, 1};
            ok = feature(h, caps.FeatureReportByteLength, en, sizeof en) &&
                 feature(h, caps.FeatureReportByteLength, cfgEs, sizeof cfgEs);
        } else if (c.type == CH9325) {
            const BYTE cfg[] = {0, 0x00, 0x4B, 0, 0, 3}; // 19200, 8 bits; the framer drops the parity bit
            ok = feature(h, caps.FeatureReportByteLength, cfg, sizeof cfg);
        } // the CH9329 keeps its serial settings in the cable
        if (!ok) { CloseHandle(h); return LINK_BUSY; }
        HidD_SetNumInputBuffers(h, 128);

        Sink sink(s);
        {
            wchar_t name[128] = {};
            HidD_GetProductString(h, name, sizeof name - 2);
            sink.info = "UT61E Display " APP_VERSION " cable log\r\ndevice: ";
            for (wchar_t ch : c.path.substr(0, c.path.find(L'#', 9))) sink.info += ch < 128 ? (char)ch : '?';
            sink.info += "\r\nname: ";
            for (const wchar_t* p = name; *p; p++) sink.info += *p < 128 ? (char)*p : '?';
            sink.info += "\r\nusage page " + std::to_string(caps.UsagePage) + ", in " + std::to_string(caps.InputReportByteLength) +
                         ", out " + std::to_string(caps.OutputReportByteLength) + ", feature " + std::to_string(caps.FeatureReportByteLength) + "\r\n";
            if (c.type == CH9329 && caps.FeatureReportByteLength) {
                std::vector<BYTE> f(caps.FeatureReportByteLength);
                sink.info += "settings: " + (HidD_GetFeature(h, f.data(), (ULONG)f.size()) ? hexLine(f.data(), (DWORD)f.size()) : std::string("not readable\r\n"));
            }
            sink.info += "reports:\r\n";
        }

        const DWORD least = c.type == CH9325 ? 9 : c.type == CP2110 ? 64 : 65;
        std::vector<BYTE> b(max((DWORD)caps.InputReportByteLength, least));
        OVERLAPPED ov = {};
        ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        HANDLE w[2] = {s.stop, ov.hEvent};
        DWORD lastPoll = GetTickCount();
        bool pending = false;
        DWORD cfgTime = GetTickCount();
        int readings = 0;
        for (;;) {
            DWORD n = 0;
            if (!pending) {
                ResetEvent(ov.hEvent);
                if (!ReadFile(h, b.data(), (DWORD)b.size(), NULL, &ov) && GetLastError() != ERROR_IO_PENDING) break;
                pending = true;
            }
            DWORD r = WaitForMultipleObjects(2, w, FALSE, 50);
            if (r == WAIT_OBJECT_0) break;
            if (r == WAIT_OBJECT_0 + 1) {
                pending = false;
                if (!GetOverlappedResult(h, &ov, &n, FALSE)) break;
                if (c.type != CH9325 || (n > 1 && b[1] != 0xF0)) sink.raw(b.data(), n); // skip empty reports
                if (c.type == CP2110) { // report id is the byte count
                    if (n > 1 && b[0] >= 1 && b[0] <= 63 && b[0] < n) sink.bytes(&b[1], b[0]);
                } else if (c.type == CH9329) { // id 0, count, data
                    if (n > 2 && b[1] >= 1 && b[1] <= 63 && b[1] + 2u <= n) sink.bytes(&b[2], b[1]);
                } else if (n > 2 && (b[1] & 0xF0) == 0xF0) { // id 0, 0xF0 + count, data
                    DWORD k = b[1] & 0x0F;
                    if (k <= 7 && k + 2 <= n) sink.bytes(&b[2], k);
                }
            }
            const DWORD t = GetTickCount();
            if (sink.shown == LINK_OK) readings = 1;
            if (c.type == CP2110 && !readings && t - cfgTime > 4000) { // try the other serial settings
                plusSerial = !plusSerial;
                cfgTime = t;
                const BYTE* cfg = plusSerial ? cfgPlus : cfgEs;
                feature(h, caps.FeatureReportByteLength, cfg, sizeof cfgEs);
            }
            const bool asked = sink.f.plus || (c.type == CP2110 && plusSerial); // a meter known to answer polls
            const DWORD quiet = asked ? 0 : 2500, every = asked ? pollMs.load() : 300;
            if ((c.type == CH9329 || (c.type == CP2110 && plusSerial)) && t - sink.lastByte > quiet && t - lastPoll >= every) {
                lastPoll = t;
                pollPlus(h, caps.OutputReportByteLength, c.type);
            }
            sink.tick();
        }
        if (pending) { DWORD n; CancelIo(h); GetOverlappedResult(h, &ov, &n, TRUE); }
        CloseHandle(ov.hEvent);
        CloseHandle(h);
        return LINK_NOT_FOUND;
    }

    static DWORD WINAPI main(LPVOID arg) {
        std::unique_ptr<std::shared_ptr<State>> own((std::shared_ptr<State>*)arg);
        State& s = **own;
        while (!s.stopped(0)) {
            LinkState e = s.port == HID_PORT ? runHid(s) : runCom(s);
            if (s.stopped(0)) break;
            report(s, e);
            if (s.stopped(1000)) break; // then try again
        }
        return 0;
    }

public:
    WPARAM id() const { return st ? st->id : 0; }
    std::wstring port() const { return st ? st->port : L""; }
    void close() {
        if (st) SetEvent(st->stop);
        st.reset();
    }
    void open(HWND wnd, const std::wstring& port) {
        close();
        st = std::make_shared<State>();
        st->wnd = wnd; st->id = ++nextId; st->port = port;
        st->stop = CreateEventW(NULL, TRUE, FALSE, NULL);
        auto* arg = new std::shared_ptr<State>(st);
        HANDLE t = CreateThread(NULL, 0, main, arg, 0, NULL);
        if (t) CloseHandle(t); else delete arg;
    }
};
