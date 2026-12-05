#include "bq/game/AssetCooker.h"

#include "bq/game/GameContent.h"
#include "bq/model/Animation.h"
#include "bq/model/Model.h"
#include "bq/vfs/LooseFileSource.h"
#include "bq/vfs/PackFileSource.h"
#include "bq/vfs/Vfs.h"
#include "bq/worldgen/StampLibrary.h"

#include <fstream>
#include <map>

namespace bq
{

namespace
{

// Authoring-only files stay out of the pack.
bool shipped(const std::filesystem::path& rel)
{
    for (const auto& part : rel)
        if (!part.empty() && part.generic_string()[0] == '.') return false; // .git, .gitattributes, editor folders
    const auto ext = rel.extension().generic_string();
    return ext != ".md" && ext != ".tmp" && ext != ".bak";
}

} // namespace

std::optional<std::string> checkArtFile(const std::string& path, const std::vector<u8>& bytes)
{
    if (path.ends_with(".bqmodel"))
    {
        auto r = model::readModel(bytes);
        if (!r.model) return r.error.empty() ? std::string("does not read") : r.error;
    }
    else if (path.ends_with(".bqanim"))
    {
        auto r = model::readClip(bytes);
        if (!r.clip) return r.error.empty() ? std::string("does not read") : r.error;
    }
    return std::nullopt;
}

CookReport cookAssets(const std::filesystem::path& assetsRoot, std::vector<u8>& pack)
{
    CookReport r;
    std::error_code ec;
    if (!std::filesystem::is_directory(assetsRoot, ec))
    {
        r.error = "no assets folder at " + assetsRoot.generic_string();
        return r;
    }

    // 1. The content must load cleanly from the loose files.
    vfs::Vfs loose;
    loose.mount("assets", std::make_unique<vfs::LooseFileSource>(assetsRoot), 0);
    std::string err;
    auto content = loadGameContent(loose, &err);
    if (!content)
    {
        r.error = "content does not load: " + err;
        return r;
    }

    // 2. Every shipped file, by its path relative to assets/.
    std::map<std::string, vfs::Bytes> files;
    for (auto it = std::filesystem::recursive_directory_iterator(assetsRoot, ec); it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
    {
        if (ec) break;
        if (!it->is_regular_file()) continue;
        const auto rel = std::filesystem::relative(it->path(), assetsRoot, ec);
        if (!shipped(rel))
        {
            r.skipped.push_back(rel.generic_string());
            continue;
        }
        std::ifstream f(it->path(), std::ios::binary);
        files[rel.generic_string()] = vfs::Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    }
    r.files = files.size();

    // 2b. Models and clips are packed as they are, so they must read now (Stage 7).
    for (const auto& [path, bytes] : files)
    {
        if (auto bad = checkArtFile(path, bytes))
        {
            r.error = path + ": " + *bad;
            return r;
        }
        if (path.ends_with(".bqmodel")) ++r.models;
        if (path.ends_with(".bqanim")) ++r.clips;
    }

    // 3. Stamp bodies cooked from their text layers once, here, instead of at every load.
    for (const auto& path : loose.list("assets:/stamps"))
    {
        if (!path.ends_with(".stamp.json")) continue;
        const auto text = loose.readText(path);
        auto meta = text ? parseStampMeta(*text) : StampParseResult{};
        if (!meta.meta) continue;
        if (text->find("\"body_file\"") != std::string::npos) continue; // already binary
        const CookedStamp* s = content->stamps.find(meta.meta->id);
        if (!s) continue;
        auto key = cookedStampPath(s->meta.id).substr(std::string_view("assets:/").size());
        files[key] = encodeCookedStamp(*text, s->body);
        ++r.cookedStamps;
    }

    pack = vfs::buildPack(files);
    r.packBytes = pack.size();

    // 4. The pack must produce the same content (and hash) as the loose folder.
    auto source = vfs::PackFileSource::fromBytes(pack, "cooked pack");
    if (!source)
    {
        r.error = "the pack image does not open";
        return r;
    }
    vfs::Vfs packed;
    packed.mount("assets", std::move(source), 100);
    auto again = loadGameContent(packed, &err);
    if (!again)
    {
        r.error = "content does not load from the pack: " + err;
        return r;
    }
    if (again->contentHash != content->contentHash)
    {
        r.error = "the pack's content hash differs from the loose assets";
        return r;
    }
    r.contentHash = content->contentHash;
    r.ok = true;
    return r;
}

bool writePackFile(const std::filesystem::path& file, const std::vector<u8>& pack)
{
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    const auto tmp = std::filesystem::path(file).concat(".tmp");
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(pack.data()), static_cast<std::streamsize>(pack.size()));
        if (!f) return false;
    }
    std::filesystem::rename(tmp, file, ec);
    return !ec;
}

} // namespace bq
