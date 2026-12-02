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
