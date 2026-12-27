#pragma once
// Minimal thread-safe logger: BQ_LOG_INFO("net", "client {} connected", id);
// Lines go to standard output (warnings and errors to standard error) and, after openFile(), to a
// file that is kept (docs/CRASH_REPORTS.md).
#include "bq/core/Types.h"

#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace bq::log
{

enum class Level { Trace, Debug, Info, Warn, Error };

void setMinLevel(Level level);
Level minLevel();
void write(Level level, std::string_view tag, std::string_view message);

struct FileOptions
{
    int keep = 5;                     // files of this name kept, the new one included
    u64 maxBytes = 10 * 1024 * 1024; // a longer log goes on in a new file (a server runs for months)
};
// From here on every line also goes to a new file DIR/NAME_<UTC time>_<process>.log. The oldest
// files of that name are deleted. False (and nothing changes) when the file can't be made.
bool openFile(const std::filesystem::path& dir, const std::string& name, const FileOptions& options = {});
void closeFile();
std::filesystem::path filePath(); // the file being written, empty without one

// A token or key that must not reach a log: wherever it appears in a line, "[hidden]" is written
// instead. Whoever gets hold of a secret registers it, so no later message can give it away.
// Shorter than 8 characters is ignored: it would hide ordinary words.
void hide(const std::string& secret);

template <class... Args>
void print(Level level, std::string_view tag, std::format_string<Args...> fmt, Args&&... args)
{
    if (level < minLevel()) return;
    write(level, tag, std::format(fmt, std::forward<Args>(args)...));
}

} // namespace bq::log

#define BQ_LOG_TRACE(tag, ...) ::bq::log::print(::bq::log::Level::Trace, tag, __VA_ARGS__)
#define BQ_LOG_DEBUG(tag, ...) ::bq::log::print(::bq::log::Level::Debug, tag, __VA_ARGS__)
#define BQ_LOG_INFO(tag, ...) ::bq::log::print(::bq::log::Level::Info, tag, __VA_ARGS__)
#define BQ_LOG_WARN(tag, ...) ::bq::log::print(::bq::log::Level::Warn, tag, __VA_ARGS__)
#define BQ_LOG_ERROR(tag, ...) ::bq::log::print(::bq::log::Level::Error, tag, __VA_ARGS__)
