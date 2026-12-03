#include "bq/ui/SoftRaster.h"

#include "bq/worldgen/WorldPreview.h"

#include <algorithm>
#include <cmath>

namespace bq::ui
{

SoftImage rasterize(const DrawList& list, const Atlas& atlas, i32 width, i32 height, Color background)
{
    SoftImage img{width, height, std::vector<u8>(static_cast<size_t>(width) * height * 4)};
    for (size_t i = 0; i < img.rgba.size(); i += 4)
    {
        img.rgba[i] = static_cast<u8>(background >> 24);
        img.rgba[i + 1] = static_cast<u8>(background >> 16);
        img.rgba[i + 2] = static_cast<u8>(background >> 8);
        img.rgba[i + 3] = static_cast<u8>(background);
    }
    const i32 as = atlas.size();
    const auto& tex = atlas.pixels();
    auto blend = [&](i32 x, i32 y, float u, float v, Color col)
    {
        const i32 tu = std::clamp(static_cast<i32>(u * static_cast<float>(as)), 0, as - 1);
        const i32 tv = std::clamp(static_cast<i32>(v * static_cast<float>(as)), 0, as - 1);
        const u8* t = &tex[(static_cast<size_t>(tv) * as + tu) * 4];
        const float cr = static_cast<float>(col >> 24) / 255.0f, cg = static_cast<float>((col >> 16) & 0xFF) / 255.0f;
        const float cb = static_cast<float>((col >> 8) & 0xFF) / 255.0f, ca = static_cast<float>(col & 0xFF) / 255.0f;
        const float sa = static_cast<float>(t[3]) / 255.0f * ca;
        u8* d = &img.rgba[(static_cast<size_t>(y) * width + x) * 4];
        const float src[3] = {static_cast<float>(t[0]) * cr, static_cast<float>(t[1]) * cg, static_cast<float>(t[2]) * cb};
        for (int k = 0; k < 3; ++k) d[k] = static_cast<u8>(std::clamp(src[k] * sa + static_cast<float>(d[k]) * (1.0f - sa), 0.0f, 255.0f));
        d[3] = static_cast<u8>(std::clamp(sa * 255.0f + static_cast<float>(d[3]) * (1.0f - sa), 0.0f, 255.0f));
    };
    auto same = [](const DrawVertex& p, const DrawVertex& q)
    { return p.x == q.x && p.y == q.y && p.u == q.u && p.v == q.v; };
    for (const DrawCommand& c : list.commands)
    {
        const i32 cx0 = std::max(0, c.clip.x), cy0 = std::max(0, c.clip.y);
        const i32 cx1 = std::min(width, c.clip.x + c.clip.w), cy1 = std::min(height, c.clip.y + c.clip.h);
        const u32 end = c.first + c.count;
        for (u32 v = c.first; v + 2 < end;)
        {
            // Quads are written as (x0,y0) (x1,y0) (x1,y1) (x0,y0) (x1,y1) (x0,y1): filled as rectangles.
            if (v + 5 < end && same(list.vertices[v], list.vertices[v + 3]) && same(list.vertices[v + 2], list.vertices[v + 4]) &&
                list.vertices[v + 1].y == list.vertices[v].y && list.vertices[v + 5].x == list.vertices[v].x)
            {
                const DrawVertex& a = list.vertices[v];
                const DrawVertex& b = list.vertices[v + 2];
                v += 6;
                const float x0 = a.x, y0 = a.y, x1 = b.x, y1 = b.y;
                if (x1 <= x0 || y1 <= y0) continue;
                const i32 px0 = std::max(cx0, static_cast<i32>(std::floor(x0))), py0 = std::max(cy0, static_cast<i32>(std::floor(y0)));
                const i32 px1 = std::min(cx1, static_cast<i32>(std::ceil(x1))), py1 = std::min(cy1, static_cast<i32>(std::ceil(y1)));
                for (i32 y = py0; y < py1; ++y)
                    for (i32 x = px0; x < px1; ++x)
                    {
                        const float tx = (static_cast<float>(x) + 0.5f - x0) / (x1 - x0), ty = (static_cast<float>(y) + 0.5f - y0) / (y1 - y0);
                        blend(x, y, a.u + (b.u - a.u) * tx, a.v + (b.v - a.v) * ty, a.color);
                    }
                continue;
            }
            // Anything else is a plain triangle (the minimap's markers).
            const DrawVertex& p0 = list.vertices[v];
            const DrawVertex& p1 = list.vertices[v + 1];
            const DrawVertex& p2 = list.vertices[v + 2];
            v += 3;
            const float area = (p1.x - p0.x) * (p2.y - p0.y) - (p1.y - p0.y) * (p2.x - p0.x);
            if (std::abs(area) < 1e-6f) continue;
            const i32 px0 = std::max(cx0, static_cast<i32>(std::floor(std::min({p0.x, p1.x, p2.x}))));
            const i32 py0 = std::max(cy0, static_cast<i32>(std::floor(std::min({p0.y, p1.y, p2.y}))));
            const i32 px1 = std::min(cx1, static_cast<i32>(std::ceil(std::max({p0.x, p1.x, p2.x}))));
            const i32 py1 = std::min(cy1, static_cast<i32>(std::ceil(std::max({p0.y, p1.y, p2.y}))));
            for (i32 y = py0; y < py1; ++y)
                for (i32 x = px0; x < px1; ++x)
                {
                    const float sx = static_cast<float>(x) + 0.5f, sy = static_cast<float>(y) + 0.5f;
                    const float w0 = ((p1.x - sx) * (p2.y - sy) - (p1.y - sy) * (p2.x - sx)) / area;
                    const float w1 = ((p2.x - sx) * (p0.y - sy) - (p2.y - sy) * (p0.x - sx)) / area;
                    const float w2 = 1.0f - w0 - w1;
                    if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) continue;
                    blend(x, y, p0.u * w0 + p1.u * w1 + p2.u * w2, p0.v * w0 + p1.v * w1 + p2.v * w2, p0.color);
                }
        }
    }
    return img;
}

bool writePng(const SoftImage& img, const std::filesystem::path& path)
{
    PreviewImage p{img.width, img.height, std::vector<u8>(static_cast<size_t>(img.width) * img.height * 3)};
    for (size_t i = 0, j = 0; i < img.rgba.size(); i += 4, j += 3)
    {
        p.rgb[j] = img.rgba[i];
        p.rgb[j + 1] = img.rgba[i + 1];
        p.rgb[j + 2] = img.rgba[i + 2];
    }
    return bq::writePng(p, path);
}

} // namespace bq::ui
