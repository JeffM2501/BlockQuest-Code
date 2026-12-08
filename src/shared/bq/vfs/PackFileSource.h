#pragma once
// .bqpak: cooked asset bundle used by Release/Shipping builds.
//
// Layout (little-endian), see docs/VFS_AND_ASSETS.md:
//   magic   "BQPK"
//   u16     version (= 1)
//   u16     flags   (reserved, 0)
//   u32     entryCount
//   entries[entryCount] { str path; u64 offset; u64 size; }   offset is from start of data blob
//   data blob
#include "bq/vfs/FileSource.h"

#include <filesystem>
#include <map>
#include <memory>

namespace bq::vfs
{

inline constexpr u16 kPackVersion = 1;

// Build a pack image from (relPath -> bytes). Used by tests now and the cooker later.
Bytes buildPack(const std::map<std::string, Bytes>& files);

class PackFileSource final : public IFileSource
{
public:
    // Returns nullptr on a malformed pack.
    static std::unique_ptr<PackFileSource> fromBytes(Bytes image, std::string label = "pack");
    static std::unique_ptr<PackFileSource> fromFile(const std::filesystem::path& file);

    std::string describe() const override { return m_label; }
    bool exists(std::string_view relPath) const override;
    std::optional<Bytes> read(std::string_view relPath) const override;
    std::vector<std::string> list(std::string_view dir, bool recursive) const override;
    std::unique_ptr<IReadStream> openRead(std::string_view relPath) const override;

private:
    struct Entry { u64 offset; u64 size; };
    std::string m_label;
    Bytes m_image;
    size_t m_dataStart = 0;
    std::map<std::string, Entry, std::less<>> m_entries;
};

} // namespace bq::vfs
