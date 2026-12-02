#include "bq/core/Platform.h"

#include <csignal>
#include <cstdlib>

#if defined(_WIN32)
#include <windows.h>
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

} // namespace bq::platform
