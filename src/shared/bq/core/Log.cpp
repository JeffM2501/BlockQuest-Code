#include "bq/core/Log.h"

#include "bq/core/Crash.h"
#include "bq/core/Platform.h"
#include "bq/core/UtcText.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <tuple>
#include <vector>

namespace bq::log
{
namespace
{
namespace fs = std::filesystem;

std::mutex g_mutex;
std::atomic<Level> g_minLevel{
#if defined(BQ_DEBUG)
    Level::Debug
#else
    Level::Info
#endif
};
const auto g_start = std::chrono::steady_clock::now();

// Under g_mutex.
FILE* g_file = nullptr;
fs::path g_dir, g_path;
std::string g_name;
FileOptions g_options;
u64 g_bytes = 0;
std::vector<std::string> g_secrets;

const char* levelName(Level l)
{
    switch (l)
    {
        case Level::Trace: return "TRACE";
        case Level::Debug: return "DEBUG";
        case Level::Info: return "INFO ";
        case Level::Warn: return "WARN ";
        case Level::Error: return "ERROR";
    }
    return "?????";
}

void clean(std::string& text)
{
    for (const std::string& s : g_secrets)
        for (size_t at = text.find(s); at != std::string::npos; at = text.find(s, at)) text.replace(at, s.size(), "[hidden]");
}

FILE* openForWriting(const fs::path& path)
{
#if defined(_WIN32)
    return _wfopen(path.c_str(), L"wb"); // the C runtime lets others read it meanwhile
#else
    return std::fopen(path.c_str(), "wb");
#endif
}

// The oldest files of this name go, all but `keep`. One that another running game still writes
// can't be deleted on Windows; the next start takes it.
void prune(const fs::path& dir, const std::string& name, int keep)
{
    std::vector<fs::path> files;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
    {
        const std::string f = it->path().filename().string();
        // NAME_ and a digit: "client_2026..." but not "client_notes.log".
        if (f.starts_with(name + "_") && f.ends_with(".log") && f.size() > name.size() + 1 && f[name.size() + 1] >= '0' && f[name.size() + 1] <= '9')
            files.push_back(it->path());
    }
    std::sort(files.begin(), files.end());
    for (size_t i = 0; i + static_cast<size_t>(std::max(1, keep)) < files.size(); ++i) fs::remove(files[i], ec);
}

bool openNext()
{
    std::error_code ec;
    fs::create_directories(g_dir, ec);
    // Numbered within the process: two in the same second still sort by age.
    static u32 number = 0;
    const fs::path path = g_dir / std::format("{}_{}_{:03}_{}.log", g_name, fileStamp(), ++number, platform::processId());
    FILE* f = openForWriting(path);
    if (!f) return false;
    if (g_file) std::fclose(g_file);
    g_file = f;
    g_path = path;
    g_bytes = 0;
    crash::setLogFile(path);
    prune(g_dir, g_name, g_options.keep);
    return true;
}
} // namespace

void setMinLevel(Level level) { g_minLevel.store(level); }
Level minLevel() { return g_minLevel.load(); }

bool openFile(const fs::path& dir, const std::string& name, const FileOptions& options)
{
    std::lock_guard lock(g_mutex);
    const auto before = std::tuple{g_dir, g_name, g_options.keep, g_options.maxBytes};
    g_dir = dir;
    g_name = name;
    g_options = options;
    if (openNext()) return true;
    std::tie(g_dir, g_name, g_options.keep, g_options.maxBytes) = before;
    return false;
}

void closeFile()
{
    std::lock_guard lock(g_mutex);
    if (g_file) std::fclose(g_file);
    g_file = nullptr;
    g_path.clear();
    crash::setLogFile({});
}

fs::path filePath()
{
    std::lock_guard lock(g_mutex);
    return g_path;
}

void hide(const std::string& secret)
{
    if (secret.size() < 8) return;
    std::lock_guard lock(g_mutex);
    if (std::find(g_secrets.begin(), g_secrets.end(), secret) != g_secrets.end()) return;
    g_secrets.push_back(secret);
    crash::hide(secret);
}

void write(Level level, std::string_view tag, std::string_view message)
{
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_start).count();
    std::string line = std::format("[{:9.3f}] {} [{}] {}\n", t, levelName(level), tag, message);
    std::lock_guard lock(g_mutex);
    clean(line);
    if (level == Level::Error) crash::setLastError(line);
    FILE* out = level >= Level::Warn ? stderr : stdout;
    std::fwrite(line.data(), 1, line.size(), out);
    std::fflush(out);
    if (!g_file) return;
    // Written through at once: the last lines before a crash are the ones that matter.
    std::fwrite(line.data(), 1, line.size(), g_file);
    std::fflush(g_file);
    g_bytes += line.size();
    if (g_bytes >= g_options.maxBytes && !openNext()) g_bytes = 0; // disk trouble: go on in this one
}

} // namespace bq::log
