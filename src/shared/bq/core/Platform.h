#pragma once
#include <filesystem>
#include <optional>
#include <string>

namespace bq::platform {

// Directory containing the running executable.
std::filesystem::path executableDir();

// Environment variable lookup (nullopt if unset or empty).
std::optional<std::string> getEnv(const char* name);

// Install a Ctrl+C / SIGTERM handler that sets the returned flag.
// Safe to call more than once; always returns the same flag.
const volatile bool& installShutdownSignalHandler();

} // namespace bq::platform
