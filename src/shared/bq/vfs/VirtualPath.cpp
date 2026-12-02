#include "bq/vfs/VirtualPath.h"

#include <vector>

namespace bq::vfs
{

std::optional<std::string> normalizeRelative(std::string_view raw)
{
    std::string s(raw);
    for (char& c : s)
    {
        if (c == '\\') c = '/';
        if (c == '\0') return std::nullopt;
    }
    if (!s.empty() && s.front() == '/') return std::nullopt;   // absolute
    if (s.find(':') != std::string::npos) return std::nullopt; // drive letter / stray mount

    std::vector<std::string_view> parts;
    std::string_view view(s);
    size_t start = 0;
    while (start <= view.size())
    {
        size_t end = view.find('/', start);
        if (end == std::string_view::npos) end = view.size();
        std::string_view part = view.substr(start, end - start);
        if (part == "..") return std::nullopt;
        if (!part.empty() && part != ".") parts.push_back(part);
        start = end + 1;
    }

    std::string out;
    for (size_t i = 0; i < parts.size(); ++i)
    {
        if (i) out += '/';
        out += parts[i];
    }
    return out;
}

std::optional<VirtualPath> parseVirtualPath(std::string_view text)
{
    const size_t sep = text.find(":/");
    if (sep == std::string_view::npos || sep == 0) return std::nullopt;
    std::string_view mount = text.substr(0, sep);
    for (char c : mount)
    {
        const bool okChar = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        if (!okChar) return std::nullopt;
    }
    auto rel = normalizeRelative(text.substr(sep + 2));
    if (!rel) return std::nullopt;
    return VirtualPath{std::string(mount), std::move(*rel)};
}

bool isUnderDirectory(std::string_view path, std::string_view dir, bool recursive)
{
    std::string_view rest = path;
    if (!dir.empty())
    {
        if (path.size() <= dir.size() || path.substr(0, dir.size()) != dir || path[dir.size()] != '/')
            return false;
        rest = path.substr(dir.size() + 1);
    }
    return recursive || rest.find('/') == std::string_view::npos;
}

} // namespace bq::vfs
