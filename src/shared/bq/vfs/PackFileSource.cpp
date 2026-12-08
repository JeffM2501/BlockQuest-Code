#include "bq/vfs/PackFileSource.h"

#include "bq/core/BinaryIO.h"
#include "bq/core/Log.h"
#include "bq/vfs/LooseFileSource.h"
#include "bq/vfs/VirtualPath.h"

#include <memory>

namespace bq::vfs
{

Bytes buildPack(const std::map<std::string, Bytes>& files)
{
    Bytes out;
    BinaryWriter w(out);
    w.magic("BQPK");
    w.u16v(kPackVersion);
    w.u16v(0);
    w.u32v(static_cast<u32>(files.size()));
    u64 offset = 0;
    for (const auto& [path, data] : files)
    {
        w.str(path);
        w.u64v(offset);
        w.u64v(data.size());
        offset += data.size();
    }
    for (const auto& [path, data] : files) w.bytes(data);
    return out;
}

std::unique_ptr<PackFileSource> PackFileSource::fromBytes(Bytes image, std::string label)
{
    auto pack = std::unique_ptr<PackFileSource>(new PackFileSource());
    pack->m_label = std::move(label);
    pack->m_image = std::move(image);

    BinaryReader r(pack->m_image);
    if (!r.expectMagic("BQPK")) return nullptr;
    const u16 version = r.u16v();
    r.u16v(); // flags
    if (version != kPackVersion)
    {
        BQ_LOG_ERROR("vfs", "{}: unsupported pack version {}", pack->m_label, version);
        return nullptr;
    }
    const u32 count = r.u32v();
    for (u32 i = 0; i < count && r.ok(); ++i)
    {
        std::string path = r.str();
        Entry e{r.u64v(), r.u64v()};
        auto norm = normalizeRelative(path);
        if (!norm || *norm != path) return nullptr; // packs must store normalized paths
        pack->m_entries.emplace(std::move(path), e);
    }
    if (!r.ok()) return nullptr;
    pack->m_dataStart = r.position();
    const u64 dataSize = pack->m_image.size() - pack->m_dataStart;
    for (const auto& [path, e] : pack->m_entries)
    {
        if (e.offset > dataSize || e.size > dataSize - e.offset) return nullptr;
    }
    return pack;
}

std::unique_ptr<PackFileSource> PackFileSource::fromFile(const std::filesystem::path& file)
{
    LooseFileSource dir(file.parent_path());
    auto name = file.filename().generic_u8string();
    auto bytes = dir.read(std::string(name.begin(), name.end()));
    if (!bytes) return nullptr;
    auto label = file.generic_u8string();
    return fromBytes(std::move(*bytes), "pack:" + std::string(label.begin(), label.end()));
}

bool PackFileSource::exists(std::string_view relPath) const { return m_entries.contains(relPath); }

std::optional<Bytes> PackFileSource::read(std::string_view relPath) const
{
    auto it = m_entries.find(relPath);
    if (it == m_entries.end()) return std::nullopt;
    const auto begin = m_image.begin() + static_cast<std::ptrdiff_t>(m_dataStart + it->second.offset);
    return Bytes(begin, begin + static_cast<std::ptrdiff_t>(it->second.size));
}

std::unique_ptr<IReadStream> PackFileSource::openRead(std::string_view relPath) const
{
    auto it = m_entries.find(relPath);
    if (it == m_entries.end()) return nullptr;
    // The pack image stays in memory for the source's lifetime: read it in place.
    return std::make_unique<MemoryReadStream>(m_image.data() + m_dataStart + it->second.offset, static_cast<size_t>(it->second.size));
}

std::vector<std::string> PackFileSource::list(std::string_view dir, bool recursive) const
{
    std::vector<std::string> out;
    for (const auto& [path, e] : m_entries)
        if (isUnderDirectory(path, dir, recursive)) out.push_back(path);
    return out;
}

} // namespace bq::vfs
