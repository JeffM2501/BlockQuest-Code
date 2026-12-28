#pragma once
#include "bq/core/Types.h"

#include <filesystem>
#include <optional>
#include <string>

namespace bq::platform
{

// Directory containing the running executable.
std::filesystem::path executableDir();

// Where programs keep one user's files: %LOCALAPPDATA% on Windows, $XDG_DATA_HOME or ~/.local/share
// on Linux. Empty when there is none.
std::filesystem::path userDataDir();

// Environment variable lookup (nullopt if unset or empty).
std::optional<std::string> getEnv(const char* name);

// Install a Ctrl+C / SIGTERM handler that sets the returned flag.
// Safe to call more than once; always returns the same flag.
const volatile bool& installShutdownSignalHandler();

// The process's resident memory in bytes (working set on Windows), 0 if unknown. Load tests use
// it as a leak guard.
u64 processMemoryBytes();

u32 processId();

} // namespace bq::platform
