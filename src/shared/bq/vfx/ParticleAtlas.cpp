#include "bq/vfx/ParticleAtlas.h"

#include "bq/render/AtlasPacker.h"
#include "bq/vfs/Vfs.h"
#include "bq/vfx/VfxDefs.h"

#include <algorithm>
#include <format>

namespace bq::vfx
{

std::optional<ParticleAtlas> packParticleAtlas(std::vector<SpriteImage> sprites, i32 maxSize, std::string* error)
{
    ParticleAtlas out;
    std::sort(sprites.begin(), sprites.end(), [](const SpriteImage& a, const SpriteImage& b)
    { return a.height != b.height ? a.height > b.height : a.name < b.name; });

    for (i32 size = 64; size <= maxSize; size *= 2)
    {
        struct Place
        {
            i32 x, y;
        };
        std::vector<Place> places;
        i32 x = 0, y = 0, shelf = 0;
        bool fits = true;
        for (const auto& s : sprites)
        {
            const i32 w = s.width + 2 * kSpritePadding, h = s.height + 2 * kSpritePadding;
            if (x + w > size)
            {
                x = 0;
                y += shelf;
                shelf = 0;
            }
            if (w > size || y + h > size)
            {
                fits = false;
                break;
            }
            places.push_back({x + kSpritePadding, y + kSpritePadding});
            x += w;
            shelf = std::max(shelf, h);
        }
        if (!fits) continue;

        out.size = size;
        out.rgba.assign(static_cast<size_t>(size) * size * 4, 0);
        const float inv = 1.0f / static_cast<float>(size);
        for (size_t i = 0; i < sprites.size(); ++i)
        {
            const auto& s = sprites[i];
            const auto [px, py] = places[i];
            // Copy with the edges repeated into the padding.
            for (i32 yy = -kSpritePadding; yy < s.height + kSpritePadding; ++yy)
                for (i32 xx = -kSpritePadding; xx < s.width + kSpritePadding; ++xx)
                {
                    const i32 sx = std::clamp(xx, 0, s.width - 1), sy = std::clamp(yy, 0, s.height - 1);
                    const u8* src = &s.rgba[(static_cast<size_t>(sy) * s.width + sx) * 4];
                    u8* dst = &out.rgba[(static_cast<size_t>(py + yy) * size + (px + xx)) * 4];
                    std::copy(src, src + 4, dst);
                }
            out.rects[s.name] = {static_cast<float>(px) * inv, static_cast<float>(py) * inv,
                static_cast<float>(px + s.width) * inv, static_cast<float>(py + s.height) * inv};
        }
        return out;
    }
    if (error) *error = std::format("{} particle sprites don't fit in a {} px atlas", sprites.size(), maxSize);
    return std::nullopt;
}

std::optional<ParticleAtlas> buildParticleAtlas(const vfs::Vfs& vfs, i32 maxSize, std::string* error)
{
    std::vector<SpriteImage> sprites;
    std::vector<std::string> warnings;
    for (const auto& path : vfs.list(kParticleTextureDir, false))
    {
        if (!path.ends_with(".png")) continue;
        const auto slash = path.find_last_of('/');
        const std::string name = path.substr(slash + 1, path.size() - slash - 1 - 4);
        auto bytes = vfs.read(path);
        std::string err;
        auto img = bytes ? decodePng(*bytes, name, &err) : std::nullopt;
        if (!img)
        {
            warnings.push_back(std::format("{}: {}", path, bytes ? err : "unreadable"));
            continue;
        }
        if (img->width > kMaxSpriteSize || img->height > kMaxSpriteSize)
        {
            warnings.push_back(std::format("{}: {} x {} is bigger than {} px", path, img->width, img->height, kMaxSpriteSize));
            continue;
        }
        sprites.push_back({name, img->width, img->height, std::move(img->rgba)});
    }
    auto atlas = packParticleAtlas(std::move(sprites), maxSize, error);
    if (atlas) atlas->warnings = std::move(warnings);
    return atlas;
}

} // namespace bq::vfx
