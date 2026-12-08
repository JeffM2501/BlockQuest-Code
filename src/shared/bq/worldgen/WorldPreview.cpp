#include "bq/worldgen/WorldPreview.h"

#include "bq/core/Hash.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>

namespace bq
{

namespace
{

u32 stampTypeColor(const std::string& type)
{
    if (type == "camp") return 0xF08A24FF;
    if (type == "ruin") return 0x8A6FB0FF;
    if (type == "shrine") return 0x37C4D8FF;
    if (type == "outpost") return 0xD8433AFF;
    return 0xFF00FFFF;
}

} // namespace

u32 townDistrictColor(std::string_view d)
{
    if (d == "temple") return 0xF2F2F2FF;
    if (d == "market") return 0xF2C230FF;
    if (d == "crafting") return 0xB5651DFF;
    if (d == "farm") return 0x9BC53DFF;
    if (d == "guild") return 0x5B5BD6FF;
    if (d == "guard") return 0xC0392BFF;
    if (d == "wall") return 0x555555FF;
    if (d == "plaza") return 0xC8B89AFF;
    if (d == "civic") return 0x2E9C9CFF;
    if (d == "water") return 0x3A7BD5FF; // wells, ponds, fountains
    return 0xE08E6BFF; // houses and anything else
}

PreviewImage renderWorldPreview(const WorldGenerator& gen, i32 centerX, i32 centerZ, i32 radius, i32 mpp)
{
    mpp = std::max(1, mpp);
    PreviewImage img;
    img.width = img.height = (2 * radius) / mpp;
    img.rgb.assign(static_cast<size_t>(img.width * img.height * 3), 0);
    const auto& biomes = gen.data().biomes;

    // Lakes and streams are gathered once for the whole map (a per-pixel query would repeat it).
    const auto waterArea = gen.water().gather(centerX - radius, centerZ - radius, centerX + radius, centerZ + radius);
    std::vector<float> heights(static_cast<size_t>(img.width * img.height));
    std::vector<i32> levels(heights.size(), kNoWater);
    for (i32 py = 0; py < img.height; ++py)
        for (i32 px = 0; px < img.width; ++px)
        {
            const i32 wx = centerX - radius + px * mpp, wz = centerZ - radius + py * mpp;
            const size_t i = static_cast<size_t>(py * img.width + px);
            heights[i] = gen.landHeight(wx, wz);
            levels[i] = gen.water().apply(waterArea, wx, wz, heights[i]);
        }

    for (i32 py = 0; py < img.height; ++py)
        for (i32 px = 0; px < img.width; ++px)
        {
            const i32 wx = centerX - radius + px * mpp, wz = centerZ - radius + py * mpp;
            const float h = heights[static_cast<size_t>(py * img.width + px)];
            const float hw = heights[static_cast<size_t>(py * img.width + std::max(0, px - 1))];
            const float hn = heights[static_cast<size_t>(std::max(0, py - 1) * img.width + px)];
            // Light from the north-west, plus a little height tint.
            float shade = 0.85f + ((h - hw) + (h - hn)) * 0.35f / static_cast<float>(mpp);
            shade += (h - gen.data().params.seaLevel) * 0.004f;
            shade = std::clamp(shade, 0.35f, 1.35f);
            u32 c = biomes[static_cast<size_t>(gen.biomeAt(wx, wz))].mapColor;
            if (const i32 lvl = levels[static_cast<size_t>(py * img.width + px)]; lvl != kNoWater)
            {
                // Water: blue, darker where deeper.
                const float depth = static_cast<float>(lvl) + 1.0f - h;
                c = 0x3C78C8FFu;
                shade = std::clamp(1.15f - depth * 0.08f, 0.6f, 1.15f);
            }
            u8* out = &img.rgb[static_cast<size_t>((py * img.width + px) * 3)];
            for (int ch = 0; ch < 3; ++ch)
            {
                const float v = static_cast<float>((c >> (24 - ch * 8)) & 0xFFu) * shade;
                out[ch] = static_cast<u8>(std::clamp(v, 0.0f, 255.0f));
            }
        }

    // Town roads and plazas: their block's look, roughly (grey).
    auto put = [&](i32 wx, i32 wz, u32 c)
    {
        const i32 px = (wx - (centerX - radius)) / mpp, py = (wz - (centerZ - radius)) / mpp;
        if (px < 0 || py < 0 || px >= img.width || py >= img.height) return;
        u8* out = &img.rgb[static_cast<size_t>((py * img.width + px) * 3)];
        for (int ch = 0; ch < 3; ++ch) out[ch] = static_cast<u8>((c >> (24 - ch * 8)) & 0xFFu);
    };
    for (const auto& r : gen.placer().roadsTouching(centerX - radius, centerZ - radius, centerX + radius - 1, centerZ + radius - 1))
    {
        const i32 w = static_cast<i32>(std::ceil(r.halfWidth)) + 1;
        for (i32 z = std::min(r.z1, r.z2) - w; z <= std::max(r.z1, r.z2) + w; z += 1)
            for (i32 x = std::min(r.x1, r.x2) - w; x <= std::max(r.x1, r.x2) + w; x += 1)
                if (r.covers(x, z)) put(x, z, 0x9A938AFFu);
    }

    // Overworld roads (docs/WORLDGEN.md#roads): the same grey, a pixel or more wide; bridges brown.
    for (const auto& road : gen.roads().roadsTouching(centerX - radius, centerZ - radius, centerX + radius - 1, centerZ + radius - 1))
    {
        const i32 w = std::max(0, static_cast<i32>(road->halfWidth) / mpp); // 1 px at most map scales
        for (size_t k = 0; k + 1 < road->points.size(); ++k)
        {
            const auto& a = road->points[k];
            const auto& b = road->points[k + 1];
            const float len = std::sqrt((b.x - a.x) * (b.x - a.x) + (b.z - a.z) * (b.z - a.z));
            const i32 steps = std::max(1, static_cast<i32>(len / static_cast<float>(mpp) * 2.0f));
            for (i32 s = 0; s <= steps; ++s)
            {
                const float t = static_cast<float>(s) / static_cast<float>(steps);
                const i32 x = static_cast<i32>(std::floor(a.x + (b.x - a.x) * t)), z = static_cast<i32>(std::floor(a.z + (b.z - a.z) * t));
                for (i32 dz = -w; dz <= w; ++dz)
                    for (i32 dx = -w; dx <= w; ++dx) put(x + dx * mpp, z + dz * mpp, road->spur ? 0x8A7A5CFFu : 0x5E5348FFu);
            }
        }
        for (const auto& br : road->bridges)
        {
            const Bridge::Cells c = br.cells();
            for (i32 along = c.along0; along <= c.along1; ++along)
                for (i32 across = c.across0 - 1; across <= c.across1 + 1; ++across)
                    put(br.alongX() ? along : across, br.alongX() ? across : along, 0x8B5A2BFFu);
        }
    }

    // POI footprints: filled with the type colour (town parts: their district's, darker when
    // underground), outlined in black.
    for (const auto& p : placementsAround(gen, centerX, centerZ, radius))
    {
        u32 c = stampTypeColor(p.stamp->meta.type);
        if (p.stamp->meta.town)
        {
            c = townDistrictColor(p.stamp->meta.town->district);
            if (!p.level) c = ((c >> 1) & 0x7F7F7F00u) | 0xFFu;
            if (p.stamp->meta.town->district == "plaza") continue; // the paving shows it
        }
        const i32 x0 = (p.minX - (centerX - radius)) / mpp, x1 = (p.minX + p.sizeX - 1 - (centerX - radius)) / mpp;
        const i32 z0 = (p.minZ - (centerZ - radius)) / mpp, z1 = (p.minZ + p.sizeZ - 1 - (centerZ - radius)) / mpp;
        for (i32 py = z0 - 1; py <= z1 + 1; ++py)
            for (i32 px = x0 - 1; px <= x1 + 1; ++px)
            {
                if (px < 0 || py < 0 || px >= img.width || py >= img.height) continue;
                const bool edge = px < x0 || px > x1 || py < z0 || py > z1;
                u8* out = &img.rgb[static_cast<size_t>((py * img.width + px) * 3)];
                for (int ch = 0; ch < 3; ++ch) out[ch] = edge ? 0 : static_cast<u8>((c >> (24 - ch * 8)) & 0xFFu);
            }
    }
    return img;
}

bool writePpm(const PreviewImage& img, const std::filesystem::path& path)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    f << "P6\n"
      << img.width << ' ' << img.height << "\n255\n";
    f.write(reinterpret_cast<const char*>(img.rgb.data()), static_cast<std::streamsize>(img.rgb.size()));
    return static_cast<bool>(f);
}

namespace
{

u32 crc32(const u8* data, size_t n, u32 crc = 0)
{
    static u32 table[256];
    static bool init = false;
    if (!init)
    {
        for (u32 i = 0; i < 256; ++i)
        {
            u32 c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        init = true;
    }
    crc = ~crc;
    for (size_t i = 0; i < n; ++i) crc = table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    return ~crc;
}

void putU32(std::vector<u8>& out, u32 v)
{
    out.push_back(static_cast<u8>(v >> 24));
    out.push_back(static_cast<u8>(v >> 16));
    out.push_back(static_cast<u8>(v >> 8));
    out.push_back(static_cast<u8>(v));
}

void pngChunk(std::vector<u8>& out, const char* type, const std::vector<u8>& data)
{
    putU32(out, static_cast<u32>(data.size()));
    const size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    putU32(out, crc32(out.data() + start, out.size() - start));
}

} // namespace

bool writePng(const PreviewImage& img, const std::filesystem::path& path)
{
    // Raw scanlines with filter byte 0.
    std::vector<u8> raw;
    raw.reserve(static_cast<size_t>(img.height) * (static_cast<size_t>(img.width) * 3 + 1));
    for (i32 y = 0; y < img.height; ++y)
    {
        raw.push_back(0);
        const u8* row = &img.rgb[static_cast<size_t>(y * img.width * 3)];
        raw.insert(raw.end(), row, row + static_cast<size_t>(img.width) * 3);
    }
    // zlib stream of stored (uncompressed) deflate blocks.
    std::vector<u8> z = {0x78, 0x01};
    for (size_t pos = 0; pos < raw.size() || raw.empty();)
    {
        const size_t len = std::min<size_t>(65535, raw.size() - pos);
        const bool last = pos + len >= raw.size();
        z.push_back(last ? 1 : 0);
        z.push_back(static_cast<u8>(len));
        z.push_back(static_cast<u8>(len >> 8));
        z.push_back(static_cast<u8>(~len));
        z.push_back(static_cast<u8>(~len >> 8));
        z.insert(z.end(), raw.begin() + static_cast<std::ptrdiff_t>(pos), raw.begin() + static_cast<std::ptrdiff_t>(pos + len));
        pos += len;
        if (last) break;
    }
    u32 a = 1, b = 0;
    for (u8 v : raw)
    {
        a = (a + v) % 65521u;
        b = (b + a) % 65521u;
    }
    putU32(z, (b << 16) | a);

    std::vector<u8> png = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A}; // PNG signature
    std::vector<u8> ihdr;
    putU32(ihdr, static_cast<u32>(img.width));
    putU32(ihdr, static_cast<u32>(img.height));
    ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0}); // 8-bit RGB
    pngChunk(png, "IHDR", ihdr);
    pngChunk(png, "IDAT", z);
    pngChunk(png, "IEND", {});

    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    return static_cast<bool>(f);
}

std::vector<PlacedStamp> placementsAround(const WorldGenerator& gen, i32 centerX, i32 centerZ, i32 radius)
{
    const auto& placer = gen.placer();
    std::vector<PlacedStamp> out;
    for (i32 rz = placer.regionOf(centerZ - radius); rz <= placer.regionOf(centerZ + radius - 1); ++rz)
        for (i32 rx = placer.regionOf(centerX - radius); rx <= placer.regionOf(centerX + radius - 1); ++rx)
            if (auto p = placer.placementInRegion(rx, rz)) out.push_back(*p);
    for (const auto& plan : townsAround(gen, centerX, centerZ, radius))
        out.insert(out.end(), plan->parts.begin(), plan->parts.end());
    return out;
}

std::vector<std::shared_ptr<const TownPlan>> townsAround(const WorldGenerator& gen, i32 centerX, i32 centerZ, i32 radius)
{
    return gen.placer().towns().plansTouching(centerX - radius, centerZ - radius, centerX + radius - 1, centerZ + radius - 1);
}

u64 placementDigest(const std::vector<PlacedStamp>& placements)
{
    u64 h = fnv1a64(std::string_view("bq-poi-v1"));
    for (const auto& p : placements)
    {
        h = fnv1a64(p.stamp->meta.id, h);
        const i32 vals[] = {p.regionX, p.regionZ, p.rotation, p.minX, p.minZ, p.groundY};
        h = fnv1a64(std::span<const u8>(reinterpret_cast<const u8*>(vals), sizeof(vals)), h);
    }
    return h;
}

std::string describePlacement(const PlacedStamp& p)
{
    return std::format("{} at ({}, {}, {}) rot {} region ({}, {})", p.stamp->meta.id, p.minX, p.groundY, p.minZ,
        p.rotation * 90, p.regionX, p.regionZ);
}

} // namespace bq
