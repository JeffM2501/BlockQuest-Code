// File helpers shared by the Editor's tabs.
#include "Tools.h"

#include <fstream>
#include <system_error>

namespace bq::editor
{

// ---- files -------------------------------------------------------------------------------------

std::string writeFileAtomic(const std::filesystem::path& file, std::span<const u8> bytes)
{
    std::error_code ec;
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
    const auto tmp = std::filesystem::path(file).concat(".tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return "can't write " + tmp.string();
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!out) return "write failed: " + tmp.string();
    }
    std::filesystem::rename(tmp, file, ec);
    if (ec) return "can't replace " + file.string() + ": " + ec.message();
    return {};
}

std::string writeFileAtomic(const std::filesystem::path& file, std::string_view text)
{
    return writeFileAtomic(file, std::span<const u8>(reinterpret_cast<const u8*>(text.data()), text.size()));
}

bool readFileBytes(const std::filesystem::path& file, std::vector<u8>& out)
{
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

} // namespace bq::editor
