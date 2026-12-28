#pragma once
// Crash reports (Stage 17 milestone 9, docs/CRASH_REPORTS.md). After install(), a crash leaves a
// folder DIR/crash_<UTC time>_<process>/ with
//   report.txt   what happened, where (function names when the build has them) and the build
//   crash.dmp    Windows: a small memory dump, for a debugger
//   last.log     a copy of the running log file
//   unseen       an empty file, until someone has been told about the report
// Nothing is sent anywhere. Then the process ends as it would have: with an error code, and on Linux
// by the same signal, so systemd and core dumps work as before.
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace bq::crash
{

struct Config
{
    std::filesystem::path dir;
    std::string about; // the report's first lines: program, build, versions
    int keep = 5;      // reports kept; the oldest go at install()
};
// Once, early in main(). False when the folder can't be made (crashes then leave nothing).
bool install(const Config& cfg);

// The newest report nobody has been told about, and marking all of them as told.
std::optional<std::filesystem::path> unseenReport(const std::filesystem::path& dir);
void markSeen(const std::filesystem::path& dir);

// For the logger: the file to copy into a report, and the last error line.
void setLogFile(const std::filesystem::path& path);
void setLastError(std::string_view line);
std::string lastError(); // empty when there was none
// A secret to blank out of an exception's text (log::hide passes them on; at most 32).
void hide(std::string_view secret);

// Test only (--crash-test KIND): crashes on purpose, in a function named after the kind: "null",
// "abort", "throw", "overflow" or "thread" (null, on another thread). Another kind returns.
void onPurpose(std::string_view kind);

} // namespace bq::crash
