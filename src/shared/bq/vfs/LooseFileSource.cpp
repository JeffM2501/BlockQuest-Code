#include "bq/vfs/LooseFileSource.h"

#include <algorithm>
#include <fstream>

namespace fs = std::filesystem;

namespace bq::vfs
{

LooseFileSource::LooseFileSource(fs::path root) : m_root(std::move(root)) {}

std::string LooseFileSource::describe() const { return "loose:" + m_root.generic_string(); }

fs::path LooseFileSource::full(std::string_view relPath) const
{
    return m_root / fs::path(std::u8string(relPath.begin(), relPath.end()));
}

bool LooseFileSource::exists(std::string_view relPath) const
{
    std::error_code ec;
    return fs::is_regular_file(full(relPath), ec);
}

std::optional<Bytes> LooseFileSource::read(std::string_view relPath) const
{
    std::ifstream in(full(relPath), std::ios::binary | std::ios::ate);
    if (!in) return std::nullopt;
    const std::streamsize size = in.tellg();
    if (size < 0) return std::nullopt;
    Bytes data(static_cast<size_t>(size));
    in.seekg(0);
    if (size > 0 && !in.read(reinterpret_cast<char*>(data.data()), size)) return std::nullopt;
    return data;
}

namespace
{

class FileReadStream final : public IReadStream
{
public:
    FileReadStream(std::ifstream in, u64 size) : m_in(std::move(in)), m_size(size) {}
    u64 size() const override { return m_size; }
    size_t read(void* dst, size_t bytes) override
    {
        const u64 n = std::min<u64>(bytes, m_size - m_pos);
        if (n == 0) return 0;
        m_in.read(static_cast<char*>(dst), static_cast<std::streamsize>(n));
        const auto got = static_cast<u64>(std::max<std::streamsize>(0, m_in.gcount()));
        m_pos += got;
        if (got < n) m_in.clear();
        return static_cast<size_t>(got);
    }
    bool seek(u64 offset) override
    {
        if (offset > m_size) return false;
        m_in.clear();
        m_in.seekg(static_cast<std::streamoff>(offset));
        if (!m_in) return false;
        m_pos = offset;
        return true;
    }
    u64 tell() const override { return m_pos; }

private:
    std::ifstream m_in;
    u64 m_size = 0, m_pos = 0;
};

} // namespace

std::unique_ptr<IReadStream> LooseFileSource::openRead(std::string_view relPath) const
{
    std::ifstream in(full(relPath), std::ios::binary | std::ios::ate);
    if (!in) return nullptr;
    const std::streamsize size = in.tellg();
    if (size < 0) return nullptr;
    in.seekg(0);
    return std::make_unique<FileReadStream>(std::move(in), static_cast<u64>(size));
}

std::vector<std::string> LooseFileSource::list(std::string_view dir, bool recursive) const
{
    std::vector<std::string> out;
    const fs::path base = dir.empty() ? m_root : full(dir);
    std::error_code ec;
    if (!fs::is_directory(base, ec)) return out;

    auto add = [&](const fs::directory_entry& e)
    {
        if (!e.is_regular_file()) return;
        auto rel = fs::relative(e.path(), m_root, ec);
        if (!ec)
        {
            auto u8 = rel.generic_u8string();
            out.emplace_back(u8.begin(), u8.end());
        }
    };
    if (recursive)
    {
        for (const auto& e : fs::recursive_directory_iterator(base, ec)) add(e);
    }
    else
    {
        for (const auto& e : fs::directory_iterator(base, ec)) add(e);
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::optional<FileTime> LooseFileSource::lastWriteTime(std::string_view relPath) const
{
    std::error_code ec;
    const auto t = fs::last_write_time(full(relPath), ec);
    if (ec) return std::nullopt;
    return static_cast<FileTime>(t.time_since_epoch().count());
}

} // namespace bq::vfs
