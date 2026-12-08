#pragma once
// Reads loose files from a directory on disk (Dev builds: assets/ directly).
#include "bq/vfs/FileSource.h"

#include <filesystem>

namespace bq::vfs
{

class LooseFileSource final : public IFileSource
{
public:
    explicit LooseFileSource(std::filesystem::path root);

    std::string describe() const override;
    bool exists(std::string_view relPath) const override;
    std::optional<Bytes> read(std::string_view relPath) const override;
    std::vector<std::string> list(std::string_view dir, bool recursive) const override;
    std::unique_ptr<IReadStream> openRead(std::string_view relPath) const override;
    std::optional<FileTime> lastWriteTime(std::string_view relPath) const override;

    const std::filesystem::path& root() const { return m_root; }

private:
    std::filesystem::path full(std::string_view relPath) const;
    std::filesystem::path m_root;
};

} // namespace bq::vfs
