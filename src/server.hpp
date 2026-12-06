#pragma once
#include <functional>
#include <string>

// A tiny HTTP server for 127.0.0.1 only (this computer). It runs on its own thread
// and calls `handler(path, body, hasHeader)` for each request; the handler's return
// value is sent back as JSON. hasHeader = the request carried "X-GD-Connect" (web pages
// in a browser can't send that header to us, so a website can't control GD).
using ConnectHandler = std::function<std::string(std::string const& path, std::string const& body, bool hasHeader)>;

// Returns an empty string on success, or what went wrong.
std::string startConnectServer(int port, ConnectHandler handler);
