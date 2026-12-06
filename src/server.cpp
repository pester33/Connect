#include "server.hpp"

#ifdef _WIN32
// Geode already includes <windows.h> everywhere, which pulls in the old <winsock.h>.
// That has everything this server needs, so only include winsock2 if nothing's loaded yet.
#if !defined(_WINSOCKAPI_) && !defined(_WINSOCK2API_)
#include <winsock2.h>
#endif
#include <windows.h>
#ifndef SO_EXCLUSIVEADDRUSE
#define SO_EXCLUSIVEADDRUSE ((int)(~SO_REUSEADDR))
#endif
using socket_t = SOCKET;
static void closeSock(socket_t s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using socket_t = int;
static constexpr socket_t INVALID_SOCKET = -1;
static void closeSock(socket_t s) { close(s); }
#endif

#include <algorithm>
#include <cctype>
#include <thread>

static constexpr size_t MAX_BODY = 32 * 1024 * 1024; // level strings can be big

static std::string lowerStr(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

static void sendAll(socket_t s, std::string const& data) {
    size_t sent = 0;
    while (sent < data.size()) {
        int n = send(s, data.data() + sent, static_cast<int>(std::min<size_t>(data.size() - sent, 1 << 20)), 0);
        if (n <= 0) return;
        sent += static_cast<size_t>(n);
    }
}

static void reply(socket_t s, int code, std::string const& body) {
    char const* status = code == 200 ? "OK" : code == 403 ? "Forbidden" : code == 404 ? "Not Found" : "Bad Request";
    std::string head = "HTTP/1.1 " + std::to_string(code) + " " + status +
        "\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) +
        "\r\nConnection: close\r\n\r\n";
    sendAll(s, head + body);
}

static void handleClient(socket_t client, ConnectHandler const& handler) {
#ifdef _WIN32
    DWORD timeout = 15000;
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char const*>(&timeout), sizeof(timeout));
#else
    timeval tv { 15, 0 };
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif
    std::string data;
    char buf[65536];
    size_t headerEnd = std::string::npos;
    while (headerEnd == std::string::npos) {
        int n = recv(client, buf, sizeof(buf), 0);
        if (n <= 0) return;
        data.append(buf, static_cast<size_t>(n));
        headerEnd = data.find("\r\n\r\n");
        if (headerEnd == std::string::npos && data.size() > 64 * 1024) return reply(client, 400, R"({"ok":false,"error":"headers too big"})");
    }
    std::string head = data.substr(0, headerEnd);
    std::string body = data.substr(headerEnd + 4);

    // request line: METHOD PATH HTTP/1.1
    auto lineEnd = head.find("\r\n");
    std::string requestLine = head.substr(0, lineEnd);
    auto sp1 = requestLine.find(' ');
    auto sp2 = requestLine.find(' ', sp1 + 1);
    if (sp1 == std::string::npos || sp2 == std::string::npos) return reply(client, 400, R"({"ok":false,"error":"bad request"})");
    std::string method = requestLine.substr(0, sp1);
    std::string path = requestLine.substr(sp1 + 1, sp2 - sp1 - 1);

    size_t contentLength = 0;
    bool hasHeader = false;
    std::string lowerHead = lowerStr(head);
    size_t pos = 0;
    while ((pos = lowerHead.find("\r\n", pos)) != std::string::npos) {
        pos += 2;
        auto end = lowerHead.find("\r\n", pos);
        std::string line = lowerHead.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        if (line.rfind("content-length:", 0) == 0) {
            try { contentLength = std::stoull(line.substr(15)); } catch (...) { contentLength = 0; }
        } else if (line.rfind("x-gd-connect:", 0) == 0) {
            hasHeader = true;
        } else if (line.rfind("origin:", 0) == 0) {
            // anything coming from a web page is refused
            return reply(client, 403, R"({"ok":false,"error":"requests from web pages are not allowed"})");
        }
    }
    if (contentLength > MAX_BODY) return reply(client, 400, R"({"ok":false,"error":"request too big"})");
    while (body.size() < contentLength) {
        int n = recv(client, buf, sizeof(buf), 0);
        if (n <= 0) return;
        body.append(buf, static_cast<size_t>(n));
    }
    body.resize(std::min(body.size(), contentLength));

    if (method != "POST" && method != "GET") return reply(client, 400, R"({"ok":false,"error":"use POST"})");
    if (!hasHeader) return reply(client, 403, R"({"ok":false,"error":"missing X-GD-Connect header"})");
    std::string out = handler(path, body, hasHeader);
    reply(client, 200, out);
}

std::string startConnectServer(int port, ConnectHandler handler) {
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return "couldn't start networking";
#endif
    socket_t listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == INVALID_SOCKET) return "couldn't create a socket";
#ifdef _WIN32
    BOOL exclusive = TRUE;
    setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<char const*>(&exclusive), sizeof(exclusive));
#endif
    sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<unsigned short>(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // 127.0.0.1 only: nothing outside this computer can connect
    if (bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        closeSock(listener);
        return "port " + std::to_string(port) + " is already in use";
    }
    if (listen(listener, 8) != 0) {
        closeSock(listener);
        return "couldn't listen";
    }
    std::thread([listener, handler = std::move(handler)] {
        while (true) {
            socket_t client = accept(listener, nullptr, nullptr);
            if (client == INVALID_SOCKET) continue;
            handleClient(client, handler);
            closeSock(client);
        }
    }).detach();
    return "";
}
