#include "bq/vfs/AppLogs.h"

#include "bq/core/Crash.h"
#include "bq/core/Log.h"
#include "bq/core/UtcText.h"
#include "bq/core/Version.h"
#include "bq/net/Protocol.h"
#include "bq/vfs/PathConfig.h"

#include <chrono>
#include <ctime>
#include <format>
#include <thread>

namespace bq::vfs
{

namespace
{
std::string about(const std::string& app)
{
#if defined(BQ_SHIPPING)
    const char* build = "Release";
#elif defined(BQ_DEBUG)
    const char* build = "Debug";
#else
    const char* build = "Dev";
#endif
#if defined(_WIN32)
    const char* system = "Windows";
#else
    const char* system = "Linux";
#endif
    return std::format("BlockQuest {} {}, {} build, {}, protocol v{}, built {}", app, BQ_VERSION, build, system, net::kProtocolVersion, __DATE__);
}
} // namespace

std::filesystem::path startAppLogs(const CommandLine& cli, const std::string& app)
{
    std::filesystem::path base;
    if (const auto dir = cli.get("log-dir"); dir && !dir->empty())
        base = std::filesystem::path(*dir);
    else if (const auto resolved = resolveWorkspacePaths(cli); resolved.paths) base = resolved.paths->cacheRoot / app;
    if (base.empty()) return {}; // no folders at all: the app's own start says so

    const std::string who = about(app);
    if (log::openFile(base / "logs", app)) BQ_LOG_INFO("log", "{}, {}", who, utcText(static_cast<i64>(std::time(nullptr))));
    else BQ_LOG_WARN("log", "can't write a log file in {}", (base / "logs").generic_string());
    const auto crashes = base / "crashes";
    if (!crash::install({.dir = crashes, .about = who})) BQ_LOG_WARN("log", "can't write crash reports in {}", crashes.generic_string());
    if (const auto last = crash::unseenReport(crashes)) BQ_LOG_WARN("log", "it crashed earlier; the report is in {}", last->generic_string());
    if (const auto kind = cli.get("crash-test"))
    {
        if (const int after = cli.getIntOr("crash-after", 0); after > 0)
            std::thread([kind = *kind, after]
            {
                std::this_thread::sleep_for(std::chrono::seconds(after));
                crash::onPurpose(kind);
            }).detach();
        else crash::onPurpose(*kind);
    }
    return crashes;
}

} // namespace bq::vfs
