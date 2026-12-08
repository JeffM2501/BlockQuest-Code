#include "bq/render/AtlasPacker.h"

#include "bq/vfs/Vfs.h"

#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <set>

namespace bq
{

std::optional<TileImage> decodePng(std::span<const u8> bytes, std::string id, std::string* error)
{
    int w = 0, h = 0, comp = 0;
    stbi_uc* px = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &comp, 4);
    if (!px)
    {
        if (error) *error = std::string("not a readable PNG (") + stbi_failure_reason() + ")";
        return std::nullopt;
    }
    TileImage img;
    img.id = std::move(id);
    img.width = w;
    img.height = h;
    img.rgba.assign(px, px + static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    stbi_image_free(px);
    return img;
}

i32 AtlasLayout::tileOf(const std::string& id) const
{
    auto it = index.find(id);
    return it == index.end() ? 0 : it->second;
}

void AtlasLayout::tileOrigin(i32 tile, i32& x, i32& y) const
{
    const i32 perRow = size / kTileSlot;
    x = (tile % perRow) * kTileSlot + kTileGutter;
    y = (tile / perRow) * kTileSlot + kTileGutter;
}

namespace
{

TileImage missingTile()
{
    TileImage t;
    t.width = t.height = kTileSize;
    t.rgba.resize(static_cast<size_t>(kTileSize * kTileSize * 4));
    for (i32 y = 0; y < kTileSize; ++y)
        for (i32 x = 0; x < kTileSize; ++x)
        {
            const bool magenta = ((x / 4) + (y / 4)) % 2 == 0;
            u8* p = &t.rgba[static_cast<size_t>((y * kTileSize + x) * 4)];
            p[0] = magenta ? 255 : 0;
            p[1] = 0;
            p[2] = magenta ? 255 : 0;
            p[3] = 255;
        }
    return t;
}

// Box-filter one level down (sRGB treated as linear: fine for 16 px pixel art).
std::vector<u8> downsample(const std::vector<u8>& src, i32 size)
{
    const i32 half = size / 2;
    std::vector<u8> dst(static_cast<size_t>(half * half * 4));
    for (i32 y = 0; y < half; ++y)
        for (i32 x = 0; x < half; ++x)
            for (int c = 0; c < 4; ++c)
            {
                int sum = 0;
                for (int dy = 0; dy < 2; ++dy)
                    for (int dx = 0; dx < 2; ++dx) sum += src[static_cast<size_t>(((y * 2 + dy) * size + (x * 2 + dx)) * 4 + c)];
                dst[static_cast<size_t>((y * half + x) * 4 + c)] = static_cast<u8>((sum + 2) / 4);
            }
    return dst;
}

} // namespace

std::optional<AtlasLayout> packAtlas(std::vector<TileImage> tiles, i32 maxSize, std::string* error)
{
    AtlasLayout atlas;
    std::vector<TileImage> valid;
    for (auto& t : tiles)
    {
        if (t.width != kTileSize || t.height != kTileSize || t.rgba.size() != static_cast<size_t>(kTileSize * kTileSize * 4))
        {
            atlas.warnings.push_back("texture '" + t.id + "' is " + std::to_string(t.width) + "x" + std::to_string(t.height) +
                ", expected " + std::to_string(kTileSize) + "x" + std::to_string(kTileSize) + ": skipped");
            continue;
        }
        valid.push_back(std::move(t));
    }
    std::sort(valid.begin(), valid.end(), [](const TileImage& a, const TileImage& b)
    {
        return a.id < b.id;
    });
    valid.erase(std::unique(valid.begin(), valid.end(), [](const TileImage& a, const TileImage& b)
    { return a.id == b.id; }),
        valid.end());
    valid.insert(valid.begin(), missingTile());

    const i32 count = static_cast<i32>(valid.size());
    i32 size = kTileSlot;
    while ((size / kTileSlot) * (size / kTileSlot) < count) size *= 2;
    if (size > maxSize)
    {
        if (error) *error = "block textures need a " + std::to_string(size) + " px atlas, but the device limit is " + std::to_string(maxSize);
        return std::nullopt;
    }
    atlas.size = size;
    std::vector<u8> base(static_cast<size_t>(size) * static_cast<size_t>(size) * 4, 0);
    for (i32 i = 0; i < count; ++i)
    {
        const TileImage& t = valid[static_cast<size_t>(i)];
        atlas.ids.push_back(i == 0 ? std::string() : t.id);
        if (i > 0) atlas.index[t.id] = i;
        i32 ox, oy;
        atlas.tileOrigin(i, ox, oy);
        // Copy the tile and extrude its edge pixels into the gutter (clamp addressing per tile).
        for (i32 y = -kTileGutter; y < kTileSize + kTileGutter; ++y)
            for (i32 x = -kTileGutter; x < kTileSize + kTileGutter; ++x)
            {
                const i32 sx = std::clamp(x, 0, kTileSize - 1), sy = std::clamp(y, 0, kTileSize - 1);
                const u8* s = &t.rgba[static_cast<size_t>((sy * kTileSize + sx) * 4)];
                u8* d = &base[static_cast<size_t>(((oy + y) * size + (ox + x)) * 4)];
                d[0] = s[0];
                d[1] = s[1];
                d[2] = s[2];
                d[3] = s[3];
            }
    }
    atlas.mips.push_back(std::move(base));
    for (i32 level = 1, s = size; level < kAtlasMips; ++level, s /= 2) atlas.mips.push_back(downsample(atlas.mips.back(), s));
    return atlas;
}

std::optional<AtlasLayout> buildBlockAtlas(const vfs::Vfs& vfs, i32 maxSize, std::string* error)
{
    static const std::string kRoot = "assets:/textures/blocks/";
    std::vector<TileImage> tiles;
    std::vector<std::string> warnings;
    for (const auto& path : vfs.list("assets:/textures/blocks"))
    {
        if (!path.ends_with(".png")) continue;
        std::string id = path.substr(kRoot.size(), path.size() - kRoot.size() - 4);
        auto bytes = vfs.read(path);
        std::string err;
        auto img = bytes ? decodePng(*bytes, id, &err) : std::nullopt;
        if (!img)
        {
            warnings.push_back("texture '" + id + "': " + (bytes ? err : std::string("unreadable")) + ": skipped");
            continue;
        }
        tiles.push_back(std::move(*img));
    }
    auto atlas = packAtlas(std::move(tiles), maxSize, error);
    if (atlas) atlas->warnings.insert(atlas->warnings.begin(), warnings.begin(), warnings.end());
    return atlas;
}

std::vector<AtlasLookupEntry> buildAtlasLookup(const std::vector<BlockDef>& defs, const AtlasLayout& atlas,
    std::vector<std::string>* warnings)
{
    MaterialId maxId = 0;
    for (const auto& d : defs) maxId = std::max(maxId, d.id);
    std::vector<AtlasLookupEntry> out(static_cast<size_t>(maxId + 1) * kTextureFaces);
    std::vector<AtlasLookupEntry> extra; // variant entries, appended at the end
    const float uvScale = static_cast<float>(kTileSize) / static_cast<float>(atlas.size);
    std::set<std::string> reported;
    for (const auto& d : defs)
    {
        for (int f = 0; f < kTextureFaces; ++f)
        {
            const std::string& id = d.faceTextures[static_cast<size_t>(f)];
            if (id.empty()) continue;
            i32 tile = atlas.tileOf(id);
            if (tile == 0 && warnings && reported.insert(id).second)
                warnings->push_back("block '" + d.name + "' uses unknown texture '" + id + "' (shows the missing tile)");
            const float base = kLookupTextured + (d.render == BlockRender::Cross ? kLookupCutout : 0.0f);
            auto entryFor = [&](i32 t)
            {
                i32 x, y;
                atlas.tileOrigin(t, x, y);
                return AtlasLookupEntry{static_cast<float>(x) / static_cast<float>(atlas.size),
                    static_cast<float>(y) / static_cast<float>(atlas.size), uvScale, base};
            };
            AtlasLookupEntry& e = out[static_cast<size_t>(d.id) * kTextureFaces + static_cast<size_t>(f)];
            e = entryFor(tile);
            if (tile == 0) continue;
            const std::vector<i32> variants = textureVariants(atlas, id);
            if (variants.empty()) continue;
            // Start index relative to the whole table, which `out` precedes.
            const i32 start = static_cast<i32>(out.size() + extra.size());
            for (i32 v : variants) extra.push_back(entryFor(v));
            e.flags += static_cast<float>((static_cast<i32>(variants.size()) << kLookupVariantShift) + (start << kLookupStartShift));
        }
    }
    out.insert(out.end(), extra.begin(), extra.end());
    return out;
}

std::vector<i32> textureVariants(const AtlasLayout& atlas, const std::string& id)
{
    std::vector<i32> out;
    for (i32 n = 2; n <= kMaxTextureVariants; ++n)
    {
        const i32 t = atlas.tileOf(id + kVariantSeparator + std::to_string(n));
        if (t == 0) break;
        out.push_back(t);
    }
    return out;
}

} // namespace bq
