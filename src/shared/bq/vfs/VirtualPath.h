#pragma once
// Virtual paths look like "assets:/data/game.json".
//   mount  = "assets"            (assets:, cache:, embedded:)
//   path   = "data/game.json"    (normalized: forward slashes, no "." / ".." / leading "/")
#include <optional>
#include <string>
#include <string_view>

namespace bq::vfs
{

struct VirtualPath
{
    std::string mount;
    std::string path;

    std::string str() const { return mount + ":/" + path; }
};

// Normalize a relative path. Returns nullopt for anything that could escape the
// mount root: "..", absolute paths, drive letters, NUL bytes.
std::optional<std::string> normalizeRelative(std::string_view raw);

// Parse "mount:/rel/path". Returns nullopt if malformed or unsafe.
std::optional<VirtualPath> parseVirtualPath(std::string_view text);

// True if `path` lies inside `dir` ("" = root). Non-recursive means a direct child.
bool isUnderDirectory(std::string_view path, std::string_view dir, bool recursive);

} // namespace bq::vfs
