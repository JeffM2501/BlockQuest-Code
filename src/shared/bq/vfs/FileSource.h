#pragma once
// A FileSource serves files for one VFS mount: loose directory, .bqpak bundle, or memory.
// All paths given to a FileSource are already normalized relative paths ("data/game.json").
#include "bq/core/Types.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bq::vfs
{

using Bytes = std::vector<u8>;
using FileTime = i64; // opaque, monotonic per file; only compared for change detection

// A file opened for reading a piece at a time (streamed music). Not thread-safe: one reader.
// It must not outlive the Vfs (a pack's stream reads the pack image in place).
class IReadStream
{
public:
    virtual ~IReadStream() = default;
    virtual u64 size() const = 0;
    // Reads up to `bytes` at the current position; returns how many were read (0 at the end).
    virtual size_t read(void* dst, size_t bytes) = 0;
    virtual bool seek(u64 offset) = 0;
    virtual u64 tell() const = 0;
};

// A stream over bytes in memory: owns them, or views bytes that outlive it.
class MemoryReadStream final : public IReadStream
{
public:
    explicit MemoryReadStream(Bytes owned) : m_owned(std::move(owned)), m_data(m_owned.data()), m_size(m_owned.size()) {}
    MemoryReadStream(const u8* data, size_t size) : m_data(data), m_size(size) {}
    u64 size() const override { return m_size; }
    size_t read(void* dst, size_t bytes) override;
    bool seek(u64 offset) override;
    u64 tell() const override { return m_pos; }

private:
    Bytes m_owned;
    const u8* m_data = nullptr;
    size_t m_size = 0, m_pos = 0;
};

class IFileSource
{
public:
    virtual ~IFileSource() = default;

    virtual std::string describe() const = 0;
    virtual bool exists(std::string_view relPath) const = 0;
    virtual std::optional<Bytes> read(std::string_view relPath) const = 0;
    // Files (not directories) directly or recursively under `dir` ("" = root),
    // returned as relative paths. Order is sorted for determinism.
    virtual std::vector<std::string> list(std::string_view dir, bool recursive) const = 0;
    // For hot reload. Sources that never change (packs, memory) return nullopt.
    virtual std::optional<FileTime> lastWriteTime(std::string_view) const { return std::nullopt; }
    // Opens a file to read a piece at a time. The default reads it whole into memory.
    virtual std::unique_ptr<IReadStream> openRead(std::string_view relPath) const;
};

} // namespace bq::vfs
