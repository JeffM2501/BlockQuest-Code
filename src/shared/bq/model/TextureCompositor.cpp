#include "bq/model/TextureCompositor.h"

#include "bq/vfs/Vfs.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>

namespace bq::model
{

namespace
{

// Fast 256-entry sRGB <-> linear LUTs for accurate anti-aliased linear-space layer compositing.
const std::array<float, 256>& srgbToLinLut()
{
    static const auto lut = []
    {
        std::array<float, 256> t{};
        for (int i = 0; i < 256; ++i)
        {
            const float s = static_cast<float>(i) / 255.0f;
            t[static_cast<size_t>(i)] = s <= 0.04045f ? (s / 12.92f) : std::pow((s + 0.055f) / 1.055f, 2.4f);
        }
        return t;
    }();
    return lut;
}

u8 linToSrgbByte(float lin)
{
    const float c = std::clamp(lin, 0.0f, 1.0f);
    const float s = c <= 0.0031308f ? (c * 12.92f) : (1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f);
    return static_cast<u8>(std::clamp(s * 255.0f + 0.5f, 0.0f, 255.0f));
}

} // namespace

// ---- LayerLibrary -------------------------------------------------------------------------------

bool LayerLibrary::load(const vfs::Vfs& vfs, std::vector<std::string>* warnings)
{
    m_images.clear();
    const std::string root = "assets:/textures/models/layers/";
    for (const auto& path : vfs.list("assets:/textures/models/layers"))
    {
        if (!path.ends_with(".png") || !path.starts_with(root)) continue;
        // Store id as "layers/<subpath>" so it matches layers.json cleanly.
        const std::string id = "layers/" + path.substr(root.size(), path.size() - root.size() - 4);
        auto bytes = vfs.read(path);
        std::string err;
        auto img = bytes ? decodePng(*bytes, id, &err) : std::nullopt;
        if (!img)
        {
            if (warnings) warnings->push_back(path + ": " + (bytes ? err : std::string("unreadable")));
            continue;
        }
        if ((img->width != 16 && img->width != 32) || img->width != img->height)
        {
            if (warnings) warnings->push_back(std::format("{}: {}x{} (expected 16x16 or 32x32), skipped", path, img->width, img->height));
            continue;
        }
        m_images[img->id] = std::move(*img);
    }
    return !m_images.empty();
}

void LayerLibrary::add(TileImage img)
{
    if (img.width > 0 && img.height > 0 && !img.id.empty()) m_images[img.id] = std::move(img);
}

const TileImage* LayerLibrary::find(const std::string& id) const
{
    auto it = m_images.find(id);
    return it == m_images.end() ? nullptr : &it->second;
}

// ---- CPU Linear-Space Compositor ----------------------------------------------------------------

bool compositeLayers(std::span<const LayerOp> ops, const LayerLibrary& lib, i32 size, std::vector<u8>& outRgba)
{
    if (size <= 0 || ops.empty()) return false;
    const auto& lut = srgbToLinLut();
    const size_t n = static_cast<size_t>(size) * static_cast<size_t>(size);
    std::vector<float> buf(n * 4, 0.0f); // linear RGBA

    bool drewAny = false;
    for (const LayerOp& op : ops)
    {
        const TileImage* img = lib.find(op.textureId);
        if (!img || img->width <= 0 || img->height <= 0) continue;

        const float tr = lut[(op.tint >> 24) & 0xFFu];
        const float tg = lut[(op.tint >> 16) & 0xFFu];
        const float tb = lut[(op.tint >> 8) & 0xFFu];
        const float ta = static_cast<float>(op.tint & 0xFFu) / 255.0f;

        for (i32 y = 0; y < size; ++y)
        {
            const i32 sy = (y * img->height) / size;
            for (i32 x = 0; x < size; ++x)
            {
                const i32 sx = (x * img->width) / size;
                const u8* sp = &img->rgba[static_cast<size_t>((sy * img->width + sx) * 4)];
                const float sa = (static_cast<float>(sp[3]) / 255.0f) * ta;
                if (sa <= 0.0f) continue;

                const float sr = lut[sp[0]] * tr;
                const float sg = lut[sp[1]] * tg;
                const float sb = lut[sp[2]] * tb;

                float* d = &buf[static_cast<size_t>((y * size + x) * 4)];
                if (!drewAny && op.blend == LayerBlend::AlphaOver)
                {
                    d[0] = sr;
                    d[1] = sg;
                    d[2] = sb;
                    d[3] = sa;
                }
                else if (op.blend == LayerBlend::Multiply)
                {
                    // Lerp between dst and dst*src by src alpha so transparent areas leave dst untouched.
                    d[0] = d[0] * (1.0f - sa + sa * sr);
                    d[1] = d[1] * (1.0f - sa + sa * sg);
                    d[2] = d[2] * (1.0f - sa + sa * sb);
                }
                else if (op.blend == LayerBlend::Additive)
                {
                    d[0] = std::min(1.0f, d[0] + sr * sa);
                    d[1] = std::min(1.0f, d[1] + sg * sa);
                    d[2] = std::min(1.0f, d[2] + sb * sa);
                    d[3] = std::min(1.0f, d[3] + sa * (1.0f - d[3]));
                }
                else // AlphaOver (straight alpha source-over)
                {
                    const float outA = sa + d[3] * (1.0f - sa);
                    if (outA > 1e-6f)
                    {
                        const float inv = 1.0f / outA;
                        d[0] = (sr * sa + d[0] * d[3] * (1.0f - sa)) * inv;
                        d[1] = (sg * sa + d[1] * d[3] * (1.0f - sa)) * inv;
                        d[2] = (sb * sa + d[2] * d[3] * (1.0f - sa)) * inv;
                        d[3] = outA;
                    }
                }
            }
        }
        drewAny = true;
    }

    if (!drewAny) return false;
    outRgba.resize(n * 4);
    for (size_t i = 0; i < n; ++i)
    {
        const float* s = &buf[i * 4];
        u8* d = &outRgba[i * 4];
        d[0] = linToSrgbByte(s[0]);
        d[1] = linToSrgbByte(s[1]);
        d[2] = linToSrgbByte(s[2]);
        d[3] = static_cast<u8>(std::clamp(s[3] * 255.0f + 0.5f, 0.0f, 255.0f));
    }
    return true;
}

// ---- CompositeAtlasCache (LRU Slot Pool) --------------------------------------------------------

CompositeAtlasCache::CompositeAtlasCache(i32 atlasSize) : m_atlasSize(std::max(kCompositeTexSlot, atlasSize))
{
    m_perRow = std::max(1, m_atlasSize / kCompositeTexSlot);
    const i32 cap = m_perRow * m_perRow;
    m_slots.resize(static_cast<size_t>(cap));
    const float inv = 1.0f / static_cast<float>(m_atlasSize);
    for (i32 i = 0; i < cap; ++i)
    {
        const i32 sx = (i % m_perRow) * kCompositeTexSlot;
        const i32 sy = (i / m_perRow) * kCompositeTexSlot;
        m_slots[static_cast<size_t>(i)].uvRect = glm::vec4(static_cast<float>(sx + kCompositeTexGutter) * inv,
            static_cast<float>(sy + kCompositeTexGutter) * inv, static_cast<float>(kCompositeTexSize) * inv,
            static_cast<float>(kCompositeTexSize) * inv);
    }
    m_stats.capacity = cap;
}

void CompositeAtlasCache::clear()
{
    for (auto& s : m_slots)
    {
        s.hash = 0;
        s.lastFrame = 0;
        s.occupied = false;
        s.pixels.clear();
    }
    m_byHash.clear();
    m_dirty.clear();
    m_stats.usedSlots = 0;
}

std::optional<glm::vec4> CompositeAtlasCache::resolve(const FaceLayerStack& stack, const LayerLibrary& lib, u64 frame,
    i32* budgetRemaining)
{
    if (stack.hash == 0ull || stack.ops.empty()) return std::nullopt;
    if (auto it = m_byHash.find(stack.hash); it != m_byHash.end())
    {
        Slot& s = m_slots[static_cast<size_t>(it->second)];
        s.lastFrame = frame;
        ++m_stats.hits;
        return s.uvRect;
    }

    if (budgetRemaining && *budgetRemaining <= 0) return std::nullopt;

    // Pick first free slot, else least-recently-used slot not touched on `frame`.
    i32 chosen = -1;
    u64 oldestFrame = ~0ull;
    for (i32 i = 0; i < static_cast<i32>(m_slots.size()); ++i)
    {
        const Slot& s = m_slots[static_cast<size_t>(i)];
        if (!s.occupied)
        {
            chosen = i;
            break;
        }
        if (s.lastFrame < frame && s.lastFrame < oldestFrame)
        {
            oldestFrame = s.lastFrame;
            chosen = i;
        }
    }
    if (chosen < 0) return std::nullopt; // every slot is active on this exact frame

    std::vector<u8> composited;
    if (!compositeLayers(stack.ops, lib, kCompositeTexSize, composited)) return std::nullopt;

    if (budgetRemaining) --(*budgetRemaining);
    ++m_stats.misses;

    Slot& dst = m_slots[static_cast<size_t>(chosen)];
    if (dst.occupied)
    {
        m_byHash.erase(dst.hash);
        ++m_stats.evictions;
    }
    else
    {
        ++m_stats.usedSlots;
    }
    dst.occupied = true;
    dst.hash = stack.hash;
    dst.lastFrame = frame;
    dst.pixels = std::move(composited);
    m_byHash[stack.hash] = chosen;

    // Extrude 2px clamp gutter into DirtyCompositeSlot for partial GPU sub-rect upload.
    DirtyCompositeSlot up;
    up.x = (chosen % m_perRow) * kCompositeTexSlot;
    up.y = (chosen / m_perRow) * kCompositeTexSlot;
    up.w = kCompositeTexSlot;
    up.h = kCompositeTexSlot;
    up.rgba.resize(static_cast<size_t>(kCompositeTexSlot) * static_cast<size_t>(kCompositeTexSlot) * 4);
    for (i32 y = -kCompositeTexGutter; y < kCompositeTexSize + kCompositeTexGutter; ++y)
    {
        const i32 sy = std::clamp(y, 0, kCompositeTexSize - 1);
        for (i32 x = -kCompositeTexGutter; x < kCompositeTexSize + kCompositeTexGutter; ++x)
        {
            const i32 sx = std::clamp(x, 0, kCompositeTexSize - 1);
            const u8* sp = &dst.pixels[static_cast<size_t>((sy * kCompositeTexSize + sx) * 4)];
            u8* dp = &up.rgba[static_cast<size_t>(((y + kCompositeTexGutter) * kCompositeTexSlot + (x + kCompositeTexGutter)) * 4)];
            std::memcpy(dp, sp, 4);
        }
    }
    m_dirty.push_back(std::move(up));
    ++m_stats.uploads;
    return dst.uvRect;
}

std::vector<DirtyCompositeSlot> CompositeAtlasCache::takeDirtyUploads()
{
    std::vector<DirtyCompositeSlot> out;
    out.swap(m_dirty);
    return out;
}

const std::vector<u8>* CompositeAtlasCache::pixelsForHash(u64 hash) const
{
    auto it = m_byHash.find(hash);
    if (it == m_byHash.end()) return nullptr;
    return &m_slots[static_cast<size_t>(it->second)].pixels;
}

} // namespace bq::model
