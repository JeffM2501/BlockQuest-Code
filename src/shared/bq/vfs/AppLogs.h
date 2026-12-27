#pragma once
// The game's and the server's kept logs and crash reports (docs/CRASH_REPORTS.md): one call at the
// top of main(), before anything can go wrong.
#include "bq/core/CommandLine.h"

#include <filesystem>
#include <string>

namespace bq::vfs
{

// Starts the log file and the crash handler for `app` ("client" or "server"), in cache/<app>/logs
// and cache/<app>/crashes, or in --log-dir DIR. Returns the crash folder; empty when there is no
// place to write (the program runs on without). --crash-test KIND crashes here, for tests,
// or with --crash-after SECONDS later, on a thread of its own while the program runs.
std::filesystem::path startAppLogs(const CommandLine& cli, const std::string& app);

} // namespace bq::vfs
