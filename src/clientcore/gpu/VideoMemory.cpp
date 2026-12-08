#include "gpu/VideoMemory.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <dxgi1_4.h>
#include <windows.h>

#pragma comment(lib, "dxgi.lib")
#endif

namespace bq::client
{
#if defined(_WIN32)
namespace
{
std::string narrow(const wchar_t* w)
{
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string s(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}
} // namespace

VideoMemory queryVideoMemory(const std::string& deviceName)
{
    VideoMemory best;
    IDXGIFactory4* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory4), reinterpret_cast<void**>(&factory)))) return best;
    bool matched = false;
    IDXGIAdapter1* a1 = nullptr;
    for (UINT i = 0; factory->EnumAdapters1(i, &a1) != DXGI_ERROR_NOT_FOUND; ++i)
    {
        IDXGIAdapter3* a3 = nullptr;
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(a1->GetDesc1(&desc)) && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) &&
            SUCCEEDED(a1->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&a3))))
        {
            DXGI_QUERY_VIDEO_MEMORY_INFO local{}, shared{};
            if (SUCCEEDED(a3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local)) &&
                SUCCEEDED(a3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &shared)))
            {
                VideoMemory m;
                m.ok = true;
                m.adapter = narrow(desc.Description);
                m.localUsed = local.CurrentUsage;
                m.localBudget = local.Budget;
                m.sharedUsed = shared.CurrentUsage;
                m.sharedBudget = shared.Budget;
                m.dedicated = desc.DedicatedVideoMemory;
                const bool isNamed = !deviceName.empty() && m.adapter == deviceName;
                if (!matched && (isNamed || !best.ok || m.localUsed > best.localUsed))
                {
                    best = std::move(m);
                    matched = isNamed;
                }
            }
            a3->Release();
        }
        a1->Release();
    }
    factory->Release();
    return best;
}
#else
VideoMemory queryVideoMemory(const std::string&)
{
    return {};
}
#endif
} // namespace bq::client
