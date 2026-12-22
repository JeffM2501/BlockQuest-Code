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
#include <curl/curl.h>

#include <mutex>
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

namespace
{

size_t appendBody(char* data, size_t size, size_t count, void* user)
{
    auto* body = static_cast<std::string*>(user);
    body->append(data, size * count);
    return size * count;
}

} // namespace

// Stage 16 milestone 6: libcurl (the system's package), HTTPS checked against the system's
// certificates and host name, as WinHTTP does on Windows.
HttpResponse httpRequest(const HttpRequest& req)
{
    HttpResponse res;
    ParsedUrl url;
    if (!parseUrl(req.url, url, &res.error)) return res;

    static std::once_flag once;
    static bool globalOk = false;
    std::call_once(once, []
    { globalOk = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK; });
    if (!globalOk)
    {
        res.error = "libcurl failed to start";
        return res;
    }

    CURL* curl = curl_easy_init();
    if (!curl)
    {
        res.error = "libcurl failed to make a request";
        return res;
    }
    curl_slist* headers = nullptr;
    if (!req.bearerToken.empty()) headers = curl_slist_append(headers, ("Authorization: Bearer " + req.bearerToken).c_str());
    if (!req.body.empty()) headers = curl_slist_append(headers, ("Content-Type: " + req.contentType).c_str());
    headers = curl_slist_append(headers, "Expect:"); // no 100-continue round trip

    char errBuf[CURL_ERROR_SIZE] = {};
    curl_easy_setopt(curl, CURLOPT_URL, req.url.c_str());
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, req.method.c_str());
    if (req.method != "GET")
    {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, req.body.c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(req.body.size()));
    }
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, static_cast<long>(req.timeoutMs));
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(req.timeoutMs));
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L); // called from worker threads
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
#if LIBCURL_VERSION_NUM >= 0x075500 // 7.85: the string form; the bit mask is deprecated there
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
#else
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS, static_cast<long>(CURLPROTO_HTTP | CURLPROTO_HTTPS));
#endif
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "BlockQuest");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, appendBody);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &res.body);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errBuf);

    const CURLcode rc = curl_easy_perform(curl);
    if (rc == CURLE_OK)
    {
        long status = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
        res.statusCode = static_cast<int>(status);
        res.transportOk = true;
    }
    else
    {
        res.body.clear();
        res.error = std::format("{} ({})", errBuf[0] ? errBuf : curl_easy_strerror(rc), req.url);
    }
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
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
