// File helpers shared by the Editor's tabs.
#include "Tools.h"

#include <algorithm>
#include <cctype>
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

std::vector<std::filesystem::path> listFiles(const std::filesystem::path& root, std::string_view ext)
{
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    if (!std::filesystem::exists(root, ec)) return files;
    for (auto it = std::filesystem::recursive_directory_iterator(root, ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
        if (it->is_regular_file(ec) && it->path().filename().string().ends_with(ext)) files.push_back(it->path());
    std::sort(files.begin(), files.end());
    return files;
}

std::string baseName(const std::filesystem::path& file, std::string_view ext)
{
    std::string n = file.filename().string();
    if (n.ends_with(ext) && n.size() > ext.size()) n.resize(n.size() - ext.size());
    else n = file.stem().string();
    return n;
}

bool validNewName(const std::string& name)
{
    if (name.empty() || name.front() == '/' || name.back() == '/' || name.find("//") != std::string::npos) return false;
    for (char ch : name)
        if (!std::isalnum(static_cast<unsigned char>(ch)) && ch != '_' && ch != '-' && ch != '/') return false;
    return true;
}

// ---- new files ---------------------------------------------------------------------------------

std::vector<std::filesystem::path> EditorTool::newTemplates(const vfs::WorkspacePaths& p) const { return listFiles(folder(p), extension()); }

std::string EditorTool::createFile(const std::filesystem::path& file, const std::filesystem::path& from)
{
    std::error_code ec;
    if (std::filesystem::exists(file, ec)) return file.generic_string() + " already exists";
    if (from.empty()) newDocument();
    else if (auto err = openFile(from); !err.empty())
    {
        newDocument();
        path.clear();
        return err;
    }
    nameNew(baseName(file, extension()));
    if (auto err = saveFile(file); !err.empty())
    {
        path.clear(); // never leave the template open under its own name with the new name in it
        return err;
    }
    return {};
}

} // namespace bq::editor
