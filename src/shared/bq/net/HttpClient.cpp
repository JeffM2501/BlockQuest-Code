#include "bq/net/HttpClient.h"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <format>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#include <winhttp.h>
#elif defined(__linux__)
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace bq::net
{

bool parseUrl(std::string_view url, ParsedUrl& out, std::string* err)
{
    out = {};
    auto fail = [&](const char* msg)
    {
        if (err) *err = msg;
        return false;
    };

    std::string_view rest = url;
    if (rest.starts_with("https://"))
    {
        out.https = true;
        out.port = 443;
        rest.remove_prefix(8);
    }
    else if (rest.starts_with("http://"))
    {
        out.https = false;
        out.port = 80;
        rest.remove_prefix(7);
    }
    else
    {
        return fail("URL must start with http:// or https://");
    }

    const size_t slash = rest.find('/');
    const std::string_view authority = slash == std::string_view::npos ? rest : rest.substr(0, slash);
    out.path = slash == std::string_view::npos ? std::string("/") : std::string(rest.substr(slash));
    if (authority.empty()) return fail("URL is missing a host");

    const size_t colon = authority.rfind(':');
    if (colon != std::string_view::npos && authority.find(']') == std::string_view::npos)
    {
        out.host = std::string(authority.substr(0, colon));
        const std::string_view portStr = authority.substr(colon + 1);
        int portVal = 0;
        auto [ptr, ec] = std::from_chars(portStr.data(), portStr.data() + portStr.size(), portVal);
        if (ec != std::errc{} || ptr != portStr.data() + portStr.size() || portVal < 1 || portVal > 65535)
            return fail("URL has an invalid port");
        out.port = static_cast<u16>(portVal);
    }
    else
    {
        out.host = std::string(authority);
    }

    if (out.host.empty()) return fail("URL is missing a host");
    return true;
}

#if defined(_WIN32)

namespace
{

std::wstring toWide(std::string_view s)
{
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

struct WinHttpHandle
{
    HINTERNET h = nullptr;
    explicit WinHttpHandle(HINTERNET handle = nullptr) : h(handle) {}
    ~WinHttpHandle()
    {
        if (h) WinHttpCloseHandle(h);
    }
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
    explicit operator bool() const { return h != nullptr; }
};

} // namespace

HttpResponse httpRequest(const HttpRequest& req)
{
    HttpResponse res;
    ParsedUrl url;
    if (!parseUrl(req.url, url, &res.error)) return res;

    WinHttpHandle session(WinHttpOpen(L"BlockQuest/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session)
    {
        res.error = std::format("WinHttpOpen failed ({})", GetLastError());
        return res;
    }

    const int timeout = static_cast<int>(std::clamp<u32>(req.timeoutMs, 500, 60000));
    WinHttpSetTimeouts(session.h, timeout, timeout, timeout, timeout);

    const std::wstring wHost = toWide(url.host);
    WinHttpHandle connect(WinHttpConnect(session.h, wHost.c_str(), url.port, 0));
    if (!connect)
    {
        res.error = std::format("WinHttpConnect failed ({})", GetLastError());
        return res;
    }

    const std::wstring wMethod = toWide(req.method);
    const std::wstring wPath = toWide(url.path);
    const DWORD flags = url.https ? WINHTTP_FLAG_SECURE : 0;
    WinHttpHandle request(WinHttpOpenRequest(connect.h, wMethod.c_str(), wPath.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    if (!request)
    {
        res.error = std::format("WinHttpOpenRequest failed ({})", GetLastError());
        return res;
    }

    std::wstring headers;
    if (!req.body.empty() && !req.contentType.empty())
        headers += L"Content-Type: " + toWide(req.contentType) + L"\r\n";
    if (!req.bearerToken.empty())
        headers += L"Authorization: Bearer " + toWide(req.bearerToken) + L"\r\n";

    LPCWSTR hdrPtr = headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str();
    const DWORD hdrLen = headers.empty() ? 0 : static_cast<DWORD>(headers.size());
    LPVOID bodyPtr = req.body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(req.body.data());
    const DWORD bodyLen = static_cast<DWORD>(req.body.size());

    if (!WinHttpSendRequest(request.h, hdrPtr, hdrLen, bodyPtr, bodyLen, bodyLen, 0))
    {
        res.error = std::format("WinHttpSendRequest failed ({})", GetLastError());
        return res;
    }
    if (!WinHttpReceiveResponse(request.h, nullptr))
    {
        res.error = std::format("WinHttpReceiveResponse failed ({})", GetLastError());
        return res;
    }

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    if (WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize,
            WINHTTP_NO_HEADER_INDEX))
    {
        res.statusCode = static_cast<int>(statusCode);
    }

    DWORD avail = 0;
    while (WinHttpQueryDataAvailable(request.h, &avail) && avail > 0)
    {
        const size_t prev = res.body.size();
        res.body.resize(prev + avail);
        DWORD read = 0;
        if (!WinHttpReadData(request.h, res.body.data() + prev, avail, &read))
        {
            res.body.resize(prev);
            res.error = std::format("WinHttpReadData failed ({})", GetLastError());
            return res;
        }
        res.body.resize(prev + read);
    }

    res.transportOk = true;
    return res;
}

#elif defined(__linux__)

HttpResponse httpRequest(const HttpRequest& req)
{
    HttpResponse res;
    ParsedUrl url;
    if (!parseUrl(req.url, url, &res.error)) return res;
    if (url.https)
    {
        res.error = "HTTPS on Linux requires libcurl (not yet linked); use http:// locally or behind a local reverse proxy";
        return res;
    }

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    const std::string portStr = std::to_string(url.port);
    addrinfo* addrs = nullptr;
    if (getaddrinfo(url.host.c_str(), portStr.c_str(), &hints, &addrs) != 0)
    {
        res.error = "DNS lookup failed for " + url.host;
        return res;
    }

    int fd = -1;
    for (addrinfo* p = addrs; p; p = p->ai_next)
    {
        fd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd < 0) continue;
        timeval tv{};
        tv.tv_sec = static_cast<long>(req.timeoutMs / 1000);
        tv.tv_usec = static_cast<long>((req.timeoutMs % 1000) * 1000);
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (connect(fd, p->ai_addr, p->ai_addrlen) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(addrs);

    if (fd < 0)
    {
        res.error = "Failed to connect to " + url.host + ":" + portStr;
        return res;
    }

    std::string raw = std::format("{} {} HTTP/1.1\r\nHost: {}:{}\r\nConnection: close\r\n", req.method, url.path, url.host, url.port);
    if (!req.bearerToken.empty()) raw += std::format("Authorization: Bearer {}\r\n", req.bearerToken);
    if (!req.body.empty())
    {
        raw += std::format("Content-Type: {}\r\nContent-Length: {}\r\n", req.contentType, req.body.size());
    }
    raw += "\r\n";
    raw += req.body;

    size_t sent = 0;
    while (sent < raw.size())
    {
        const ssize_t n = send(fd, raw.data() + sent, raw.size() - sent, 0);
        if (n <= 0)
        {
            close(fd);
            res.error = "send failed";
            return res;
        }
        sent += static_cast<size_t>(n);
    }

    std::string full;
    char buf[4096];
    for (;;)
    {
        const ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        full.append(buf, static_cast<size_t>(n));
    }
    close(fd);

    const size_t hdrEnd = full.find("\r\n\r\n");
    if (hdrEnd == std::string::npos)
    {
        res.error = "Malformed HTTP response";
        return res;
    }
    const size_t sp1 = full.find(' ');
    if (sp1 == std::string::npos || sp1 >= hdrEnd)
    {
        res.error = "Malformed HTTP status line";
        return res;
    }
    res.statusCode = std::atoi(full.c_str() + sp1 + 1);
    res.body = full.substr(hdrEnd + 4);
    res.transportOk = true;
    return res;
}

#else

HttpResponse httpRequest(const HttpRequest&)
{
    HttpResponse res;
    res.error = "HTTP client not implemented on this platform";
    return res;
}

#endif

} // namespace bq::net
