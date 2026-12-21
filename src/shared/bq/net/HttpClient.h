#pragma once
// Minimal cross-platform HTTP/HTTPS client for talking to the BlockQuest Master Server.
// Uses WinHTTP on Windows (native HTTP + HTTPS, zero external dependencies) and POSIX sockets
// on Linux (HTTP; HTTPS support can be plugged in via libcurl when deploying on Linux).
#include "bq/core/Types.h"

#include <string>
#include <string_view>

namespace bq::net
{

struct ParsedUrl
{
    bool https = false;
    std::string host;
    u16 port = 80;
    std::string path = "/";
};

// Parses http://host[:port][/path] or https://host[:port][/path].
bool parseUrl(std::string_view url, ParsedUrl& out, std::string* err = nullptr);

struct HttpRequest
{
    std::string method = "GET"; // "GET", "POST", "DELETE"
    std::string url;
    std::string bearerToken;    // optional Authorization: Bearer <token>
    std::string body;
    std::string contentType = "application/json";
    u32 timeoutMs = 5000;
};

struct HttpResponse
{
    bool transportOk = false; // true if we received an HTTP response from the server
    int statusCode = 0;
    std::string body;
    std::string error;

    bool is2xx() const { return transportOk && statusCode >= 200 && statusCode < 300; }
};

HttpResponse httpRequest(const HttpRequest& req);

} // namespace bq::net
