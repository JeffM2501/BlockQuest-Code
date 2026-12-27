#include "bq/core/Platform.h"

#include <csignal>
#include <cstdio>
#include <cstdlib>

#if defined(_WIN32)
#include <windows.h>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")
#else
#include <unistd.h>
#endif

namespace bq::platform
{

std::filesystem::path executableDir()
{
#if defined(_WIN32)
    wchar_t buf[MAX_PATH * 4]{};
    const DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (n == 0) return std::filesystem::current_path();
    return std::filesystem::path(buf).parent_path();
#else
    std::error_code ec;
    auto p = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (ec) return std::filesystem::current_path();
    return p.parent_path();
#endif
}

std::optional<std::string> getEnv(const char* name)
{
    const char* v = std::getenv(name);
    if (!v || !*v) return std::nullopt;
    return std::string(v);
}

namespace
{
volatile bool g_shutdownRequested = false;
extern "C" void onSignal(int) { g_shutdownRequested = true; }
} // namespace

const volatile bool& installShutdownSignalHandler()
{
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    return g_shutdownRequested;
}

u32 processId()
{
#if defined(_WIN32)
    return GetCurrentProcessId();
#else
    return static_cast<u32>(getpid());
#endif
}

u64 processMemoryBytes()
{
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) return static_cast<u64>(pmc.WorkingSetSize);
    return 0;
#else
    long pages = 0, resident = 0;
    if (FILE* f = std::fopen("/proc/self/statm", "r"))
    {
        if (std::fscanf(f, "%ld %ld", &pages, &resident) != 2) resident = 0;
        std::fclose(f);
    }
    return static_cast<u64>(resident) * static_cast<u64>(sysconf(_SC_PAGESIZE));
#endif
}

} // namespace bq::platform
