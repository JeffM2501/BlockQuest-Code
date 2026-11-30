#include "bq/core/Log.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>

namespace bq::log {
namespace {
std::mutex g_mutex;
std::atomic<Level> g_minLevel{
#if defined(BQ_DEBUG)
    Level::Debug
#else
    Level::Info
#endif
};
const auto g_start = std::chrono::steady_clock::now();

const char* levelName(Level l) {
    switch (l) {
        case Level::Trace: return "TRACE";
        case Level::Debug: return "DEBUG";
        case Level::Info:  return "INFO ";
        case Level::Warn:  return "WARN ";
        case Level::Error: return "ERROR";
    }
    return "?????";
}
} // namespace

void setMinLevel(Level level) { g_minLevel.store(level); }
Level minLevel() { return g_minLevel.load(); }

void write(Level level, std::string_view tag, std::string_view message) {
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_start).count();
    std::lock_guard lock(g_mutex);
    FILE* out = level >= Level::Warn ? stderr : stdout;
    std::fprintf(out, "[%9.3f] %s [%.*s] %.*s\n", t, levelName(level),
                 static_cast<int>(tag.size()), tag.data(),
                 static_cast<int>(message.size()), message.data());
    std::fflush(out);
}

} // namespace bq::log
