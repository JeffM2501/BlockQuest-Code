#include "bq/vfs/MemoryFileSource.h"

#include "bq/vfs/VirtualPath.h"

namespace bq::vfs
{

std::optional<Bytes> MemoryFileSource::read(std::string_view relPath) const
{
    auto it = m_files.find(std::string(relPath));
    if (it == m_files.end()) return std::nullopt;
    return it->second;
}

std::vector<std::string> MemoryFileSource::list(std::string_view dir, bool recursive) const
{
    std::vector<std::string> out;
    for (const auto& [path, data] : m_files)
    {
        if (isUnderDirectory(path, dir, recursive)) out.push_back(path);
    }
    return out;
}

} // namespace bq::vfs
