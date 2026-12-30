// Serves the overlay to an OBS Browser source on this computer only (127.0.0.1).
//   /        meter and graph      /meter   meter only      /graph   graph only
// The page asks for frames at its own size; the GUI thread renders them (the render callback).
#pragma once
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cstring>
#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <vector>
#include "../web_page.h"

enum { VIEW_METER = 1, VIEW_GRAPH = 2, VIEW_BOTH = 3 };
struct RenderJob {
    int view, w, h;
    unsigned have;            // version the page already shows
    unsigned version = 0;
    bool changed = false;
    std::vector<unsigned char> rgba;
};

class WebServer {
    int ls = -1;
    std::atomic<int> gen{0}; // goes up when the server stops, so connections to the old port end
    std::function<void(RenderJob&)> render; // called from the connection threads; must do its own locking

    static bool sendAll(int s, const char* p, size_t n) {
        while (n) {
            const ssize_t k = send(s, p, n < 65536 ? n : 65536, MSG_NOSIGNAL);
            if (k <= 0) return false;
            p += k; n -= k;
        }
        return true;
    }
    static bool reply(int s, const char* status, const char* type, const char* body, size_t n, unsigned version = 0) {
        std::string h = std::string("HTTP/1.1 ") + status + "\r\nContent-Type: " + type + "\r\nCache-Control: no-store\r\n";
        if (version) h += "X-Version: " + std::to_string(version) + "\r\n";
        if (strncmp(status, "204", 3)) h += "Content-Length: " + std::to_string(n) + "\r\n";
        h += "\r\n";
        return sendAll(s, h.data(), h.size()) && sendAll(s, body, n);
    }
    static int arg(const std::string& url, const char* key) {
        size_t p = url.find(key);
        return p == url.npos ? 0 : atoi(url.c_str() + p + strlen(key));
    }

    void serve(int s, int port, int myGen) {
        std::string in;
        char b[4096];
        for (;;) {
            size_t e;
            while ((e = in.find("\r\n\r\n")) == in.npos) {
                ssize_t k = in.size() > 32768 ? 0 : recv(s, b, sizeof b, 0);
                if (k <= 0) { close(s); return; }
                in.append(b, k);
            }
            if (myGen != gen) { close(s); return; }
            std::string head = in.substr(0, e + 2);
            in.erase(0, e + 4);
            const size_t sp = head.find(' '), sp2 = head.find(' ', sp + 1);
            const std::string url = sp2 == head.npos ? "" : head.substr(sp + 1, sp2 - sp - 1);
            // Only answer when addressed as this computer, so websites can't reach the meter by a trick host name
            std::string low = head;
            for (char& ch : low) ch = (char)tolower((unsigned char)ch);
            const std::string ports = ":" + std::to_string(port) + "\r\n";
            const bool local = low.find("\r\nhost: 127.0.0.1" + ports) != low.npos || low.find("\r\nhost: localhost" + ports) != low.npos;
            const std::string path = url.substr(0, url.find('?'));
            bool ok;
            if (head.compare(0, 4, "GET ") || !local) ok = reply(s, "403 Forbidden", "text/plain", "", 0);
            else if (path == "/" || path == "/meter" || path == "/graph")
                ok = reply(s, "200 OK", "text/html; charset=utf-8", WEB_PAGE, sizeof WEB_PAGE - 1);
            else if (path == "/frame") {
                RenderJob j;
                j.view = url.find("view=meter") != url.npos ? VIEW_METER : url.find("view=graph") != url.npos ? VIEW_GRAPH : VIEW_BOTH;
                j.w = arg(url, "&w="); j.h = arg(url, "&h="); j.have = (unsigned)arg(url, "&v=");
                if (j.w < 40 || j.h < 40 || j.w > 3840 || j.h > 2160) ok = reply(s, "400 Bad Request", "text/plain", "", 0);
                else {
                    render(j);
                    ok = j.changed ? reply(s, "200 OK", "application/octet-stream", (char*)j.rgba.data(), j.rgba.size(), j.version)
                                   : reply(s, "204 No Content", "text/plain", "", 0);
                }
            } else ok = reply(s, "404 Not Found", "text/plain", "", 0);
            if (!ok) { close(s); return; }
        }
    }

public:
    int port = 0; // 0 when not running
    bool start(int p, std::function<void(RenderJob&)> r) {
        render = std::move(r);
        ls = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (ls < 0) return false;
        int one = 1;
        setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        sockaddr_in a = {};
        a.sin_family = AF_INET; a.sin_port = htons((unsigned short)p); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(ls, (sockaddr*)&a, sizeof a) || listen(ls, 16)) { close(ls); ls = -1; return false; }
        port = p;
        std::thread([this, lsock = ls, g = gen.load()] {
            for (;;) {
                const int s = accept4(lsock, NULL, NULL, SOCK_CLOEXEC);
                if (s < 0) return; // stop() closed the listening socket
                int one = 1;
                setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
                timeval tv = {60, 0};
                setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
                std::thread([this, s, g] { serve(s, port, g); }).detach();
            }
        }).detach();
        return true;
    }
    // Closes the port; pages already open on it stop at their next request
    void stop() {
        if (ls >= 0) { shutdown(ls, SHUT_RDWR); close(ls); }
        ls = -1;
        port = 0;
        gen++;
    }
};
