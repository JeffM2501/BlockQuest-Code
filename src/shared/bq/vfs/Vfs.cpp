#include "bq/vfs/Vfs.h"

#include "bq/core/Log.h"

#include <algorithm>
#include <cstring>
#include <set>

namespace bq::vfs
{

size_t MemoryReadStream::read(void* dst, size_t bytes)
{
    const size_t n = std::min(bytes, m_size - m_pos);
    if (n) std::memcpy(dst, m_data + m_pos, n);
    m_pos += n;
    return n;
}

bool MemoryReadStream::seek(u64 offset)
{
    if (offset > m_size) return false;
    m_pos = static_cast<size_t>(offset);
    return true;
}

std::unique_ptr<IReadStream> IFileSource::openRead(std::string_view relPath) const
{
    auto bytes = read(relPath);
    return bytes ? std::make_unique<MemoryReadStream>(std::move(*bytes)) : nullptr;
}

void Vfs::mount(std::string mountName, std::unique_ptr<IFileSource> source, int priority)
{
    BQ_LOG_INFO("vfs", "mount {}:/ <- {} (priority {})", mountName, source->describe(), priority);
    auto& stack = m_mounts[std::move(mountName)];
    stack.push_back({priority, std::move(source)});
    std::stable_sort(stack.begin(), stack.end(),
        [](const Mounted& a, const Mounted& b)
    {
        return a.priority > b.priority;
    });
}

void Vfs::unmountAll(std::string_view mountName) { m_mounts.erase(std::string(mountName)); }

const IFileSource* Vfs::find(const VirtualPath& vp) const
{
    auto it = m_mounts.find(vp.mount);
    if (it == m_mounts.end()) return nullptr;
    for (const auto& m : it->second)
        if (m.source->exists(vp.path)) return m.source.get();
    return nullptr;
}

bool Vfs::exists(std::string_view virtualPath) const
{
    auto vp = parseVirtualPath(virtualPath);
    return vp && find(*vp) != nullptr;
}

std::optional<Bytes> Vfs::read(std::string_view virtualPath) const
{
    auto vp = parseVirtualPath(virtualPath);
    if (!vp)
    {
        BQ_LOG_WARN("vfs", "rejected invalid path '{}'", virtualPath);
        return std::nullopt;
    }
    const IFileSource* src = find(*vp);
    return src ? src->read(vp->path) : std::nullopt;
}

std::optional<std::string> Vfs::readText(std::string_view virtualPath) const
{
    auto bytes = read(virtualPath);
    if (!bytes) return std::nullopt;
    return std::string(bytes->begin(), bytes->end());
}

std::vector<std::string> Vfs::list(std::string_view virtualDir, bool recursive) const
{
    std::vector<std::string> out;
    auto vp = parseVirtualPath(virtualDir);
    if (!vp) return out;
    auto it = m_mounts.find(vp->mount);
    if (it == m_mounts.end()) return out;
    std::set<std::string> unique;
    for (const auto& m : it->second)
        for (auto& p : m.source->list(vp->path, recursive)) unique.insert(vp->mount + ":/" + p);
    out.assign(unique.begin(), unique.end());
    return out;
}

std::optional<FileTime> Vfs::lastWriteTime(std::string_view virtualPath) const
{
    auto vp = parseVirtualPath(virtualPath);
    if (!vp) return std::nullopt;
    const IFileSource* src = find(*vp);
    return src ? src->lastWriteTime(vp->path) : std::nullopt;
}

std::unique_ptr<IReadStream> Vfs::openRead(std::string_view virtualPath) const
{
    auto vp = parseVirtualPath(virtualPath);
    if (!vp)
    {
        BQ_LOG_WARN("vfs", "rejected invalid path '{}'", virtualPath);
        return nullptr;
    }
    const IFileSource* src = find(*vp);
    return src ? src->openRead(vp->path) : nullptr;
}

std::optional<std::string> Vfs::resolveSource(std::string_view virtualPath) const
{
    auto vp = parseVirtualPath(virtualPath);
    if (!vp) return std::nullopt;
    const IFileSource* src = find(*vp);
    return src ? std::optional(src->describe()) : std::nullopt;
}

std::vector<std::string> Vfs::describeMounts() const
{
    std::vector<std::string> lines;
    for (const auto& [name, stack] : m_mounts)
        for (const auto& m : stack)
            lines.push_back(name + ":/ [" + std::to_string(m.priority) + "] " + m.source->describe());
    std::sort(lines.begin(), lines.end());
    return lines;
}

} // namespace bq::vfs
