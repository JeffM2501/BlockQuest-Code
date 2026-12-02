#pragma once
// In-memory files: embedded fallbacks baked into the binaries, and tests.
#include "bq/vfs/FileSource.h"

#include <map>

namespace bq::vfs
{

class MemoryFileSource final : public IFileSource
{
public:
    explicit MemoryFileSource(std::string label = "memory") : m_label(std::move(label)) {}

    void add(std::string relPath, Bytes data) { m_files[std::move(relPath)] = std::move(data); }
    void addText(std::string relPath, std::string_view text)
    {
        add(std::move(relPath), Bytes(text.begin(), text.end()));
    }

    std::string describe() const override { return m_label; }
    bool exists(std::string_view relPath) const override { return m_files.contains(std::string(relPath)); }
    std::optional<Bytes> read(std::string_view relPath) const override;
    std::vector<std::string> list(std::string_view dir, bool recursive) const override;

private:
    std::string m_label;
    std::map<std::string, Bytes> m_files; // sorted => deterministic list()
};

} // namespace bq::vfs
