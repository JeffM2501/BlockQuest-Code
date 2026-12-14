#include "bq/model/ModelIcon.h"

#include "bq/model/ModelDraw.h"

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat3x3.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace bq::model
{

namespace
{

struct Tri
{
    glm::vec3 p[3];  // view space (x right, y up, z toward the viewer)
    glm::vec2 uv[3]; // atlas UV when textured
    glm::vec3 rgb;   // 0..1, shaded
    bool textured = false;
    const IconFaceImage* image = nullptr; // a face image instead of the atlas (uv is 0..1 in it)
};

glm::vec2 rotateUv(glm::vec2 uv, u8 rot)
{
    switch (rot & 3u)
    {
        case 1: return {1.0f - uv.y, uv.x};
        case 2: return {1.0f - uv.x, 1.0f - uv.y};
        case 3: return {uv.y, 1.0f - uv.x};
        default: return uv;
    }
}

glm::vec3 unpackRgb(u32 c)
{
    return {static_cast<float>((c >> 24) & 0xFFu) / 255.0f, static_cast<float>((c >> 16) & 0xFFu) / 255.0f,
        static_cast<float>((c >> 8) & 0xFFu) / 255.0f};
}

} // namespace

std::vector<u8> renderModelIcon(std::span<const IconPart> parts, i32 size, IconView view, const ModelAtlas* atlas)
{
    if (size <= 0) return {};
    glm::vec3 eyeDir = glm::normalize(glm::vec3(0.75f, 0.55f, -1.0f));
    glm::mat4 pre(1.0f);
    // Weapons lean 45 degrees so the grip's +Y runs to the upper right (seen from +X the screen's
    // right is -Z). Shields and bows stand upright, seen from -X where their faces point.
    if (view == IconView::Weapon)
    {
        eyeDir = glm::normalize(glm::vec3(1.0f, 0.15f, -0.3f));
        pre = glm::rotate(glm::mat4(1.0f), glm::radians(-45.0f), glm::vec3(1.0f, 0.0f, 0.0f));
    }
    else if (view == IconView::Offhand)
        eyeDir = glm::normalize(glm::vec3(-1.0f, 0.25f, 0.45f));
    else if (view == IconView::Portrait)
        eyeDir = glm::normalize(glm::vec3(0.4f, 0.22f, -1.0f));
    const glm::mat4 viewMat = glm::lookAt(eyeDir * 10.0f, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    const glm::vec3 light = glm::normalize(glm::vec3(0.45f, 0.8f, -0.55f));

    std::vector<Tri> tris;
    std::unordered_map<u16, PrimitiveMesh> meshes;
    std::vector<glm::mat4> mats;
    for (const IconPart& part : parts)
    {
        if (!part.model) continue;
        const Model& m = *part.model;
        if (part.matrices.size() == m.nodes.size()) mats.assign(part.matrices.begin(), part.matrices.end());
        else evaluate(m, nullptr, mats);
        for (size_t i = 0; i < m.nodes.size(); ++i)
        {
            const ModelNode& n = m.nodes[i];
            if (n.primitive == Primitive::None) continue;
            if (!part.only.empty() && (i >= part.only.size() || !part.only[i])) continue;
            const u16 key = meshKey(n.primitive, n.segments);
            auto it = meshes.find(key);
            if (it == meshes.end()) it = meshes.emplace(key, buildPrimitiveMesh(n.primitive, n.segments)).first;
            const PrimitiveMesh& mesh = it->second;
            const glm::mat4 world = pre * part.world * primitiveMatrix(n, mats[i]);
            // Cofactor matrix handles non-uniform scale and flat planes (size.y == 0) without NaN.
            const glm::vec3 c0(world[0]), c1(world[1]), c2(world[2]);
            const glm::mat3 normalMat(glm::cross(c1, c2), glm::cross(c2, c0), glm::cross(c0, c1));
            for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3)
            {
                Tri tri;
                const PrimVertex& v0 = mesh.vertices[mesh.indices[t]];
                const glm::vec3 rawN = normalMat * v0.normal;
                const float nLen = glm::length(rawN);
                if (nLen < 1e-6f) continue;
                const glm::vec3 nw = rawN / nLen;
                // A plane's front and back quads are coplanar: only rasterize the camera-facing side.
                if (n.primitive == Primitive::Plane && (viewMat * glm::vec4(nw, 0.0f)).z < 0.0f) continue;
                const u32 face = std::min<u32>(v0.face, static_cast<u32>(kFaceCount - 1));
                u32 base = n.slot == MaterialSlot::Fixed ? n.faceColor[face] : part.slotColors[static_cast<size_t>(n.slot)];
                for (const IconFaceImage& img : part.faceImages)
                    if (img.face == face && img.node == n.name && img.rgba && img.size > 0)
                    {
                        tri.image = &img;
                        base = 0xFFFFFFFFu; // the image carries the colour
                        break;
                    }
                if ((base & 0xFFu) == 0) continue; // fully transparent face
                glm::vec4 rect(0.0f);
                const FaceTexture& ft = (n.primitive == Primitive::Plane && face == 3 && n.faceTexture[3].texture < 0 && n.faceTexture[2].texture >= 0) ?
                    n.faceTexture[2] :
                    n.faceTexture[face];
                if (!tri.image && atlas && atlas->size > 0 && ft.texture >= 0 && static_cast<size_t>(ft.texture) < m.textures.size())
                {
                    if (auto rit = atlas->rects.find(m.textures[static_cast<size_t>(ft.texture)]); rit != atlas->rects.end())
                    {
                        const glm::vec4 r = rit->second;
                        rect = {r.x + ft.uv.x * r.z, r.y + ft.uv.y * r.w, ft.uv.z * r.z, ft.uv.w * r.w};
                        tri.textured = true;
                    }
                }
                for (int k = 0; k < 3; ++k)
                {
                    const PrimVertex& vk = mesh.vertices[mesh.indices[t + static_cast<size_t>(k)]];
                    tri.p[k] = glm::vec3(viewMat * world * glm::vec4(vk.pos, 1.0f));
                    if (tri.image) tri.uv[k] = vk.uv;
                    else if (tri.textured)
                    {
                        const glm::vec2 uv = rotateUv(vk.uv, ft.rotation);
                        tri.uv[k] = {rect.x + uv.x * rect.z, rect.y + uv.y * rect.w};
                    }
                }
                const float shade = 0.5f + 0.5f * std::max(0.0f, glm::dot(nw, light)) + 0.08f * std::max(0.0f, nw.y);
                tri.rgb = glm::min(unpackRgb(base) * shade, glm::vec3(1.0f));
                tris.push_back(tri);
            }
        }
    }
    if (tris.empty()) return {};

    // Frame what is drawn, rendered at twice the size and filtered down.
    glm::vec2 lo(std::numeric_limits<float>::max()), hi(std::numeric_limits<float>::lowest());
    for (const Tri& t : tris)
        for (const glm::vec3& p : t.p)
        {
            lo = glm::min(lo, glm::vec2(p));
            hi = glm::max(hi, glm::vec2(p));
        }
    const i32 big = size * 2;
    const glm::vec2 extent = hi - lo;
    const float scale = 0.84f * static_cast<float>(big) / std::max(1e-4f, std::max(extent.x, extent.y));
    const glm::vec2 centre = (lo + hi) * 0.5f;
    auto toScreen = [&](const glm::vec3& p)
    { return glm::vec3((p.x - centre.x) * scale + static_cast<float>(big) * 0.5f, static_cast<float>(big) * 0.5f - (p.y - centre.y) * scale, p.z); };

    std::vector<float> depth(static_cast<size_t>(big * big), std::numeric_limits<float>::lowest());
    std::vector<glm::vec4> color(static_cast<size_t>(big * big), glm::vec4(0.0f));
    for (const Tri& t : tris)
    {
        const glm::vec3 a = toScreen(t.p[0]), b = toScreen(t.p[1]), c = toScreen(t.p[2]);
        const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        if (std::abs(area) < 1e-6f) continue;
        const i32 x0 = std::max(0, static_cast<i32>(std::floor(std::min({a.x, b.x, c.x}))));
        const i32 x1 = std::min(big - 1, static_cast<i32>(std::ceil(std::max({a.x, b.x, c.x}))));
        const i32 y0 = std::max(0, static_cast<i32>(std::floor(std::min({a.y, b.y, c.y}))));
        const i32 y1 = std::min(big - 1, static_cast<i32>(std::ceil(std::max({a.y, b.y, c.y}))));
        for (i32 y = y0; y <= y1; ++y)
            for (i32 x = x0; x <= x1; ++x)
            {
                const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
                float w0 = (b.x - px) * (c.y - py) - (b.y - py) * (c.x - px);
                float w1 = (c.x - px) * (a.y - py) - (c.y - py) * (a.x - px);
                float w2 = (a.x - px) * (b.y - py) - (a.y - py) * (b.x - px);
                if (area < 0.0f)
                {
                    w0 = -w0;
                    w1 = -w1;
                    w2 = -w2;
                }
                if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) continue;
                const float inv = 1.0f / std::abs(area);
                const float z = (w0 * a.z + w1 * b.z + w2 * c.z) * inv;
                const size_t idx = static_cast<size_t>(y * big + x);
                if (z <= depth[idx]) continue;
                glm::vec3 rgb = t.rgb;
                if (t.image)
                {
                    const glm::vec2 uv = (w0 * t.uv[0] + w1 * t.uv[1] + w2 * t.uv[2]) * inv;
                    const i32 n = t.image->size;
                    const i32 tx = std::clamp(static_cast<i32>(uv.x * static_cast<float>(n)), 0, n - 1);
                    const i32 ty = std::clamp(static_cast<i32>(uv.y * static_cast<float>(n)), 0, n - 1);
                    const u8* texel = t.image->rgba + static_cast<size_t>(ty * n + tx) * 4u;
                    if (texel[3] < 128) continue;
                    rgb *= glm::vec3(texel[0], texel[1], texel[2]) / 255.0f;
                }
                else if (t.textured && atlas)
                {
                    const glm::vec2 uv = (w0 * t.uv[0] + w1 * t.uv[1] + w2 * t.uv[2]) * inv;
                    const i32 tx = std::clamp(static_cast<i32>(uv.x * static_cast<float>(atlas->size)), 0, atlas->size - 1);
                    const i32 ty = std::clamp(static_cast<i32>(uv.y * static_cast<float>(atlas->size)), 0, atlas->size - 1);
                    const size_t o = static_cast<size_t>(ty * atlas->size + tx) * 4u;
                    if (atlas->rgba[o + 3] < 128) continue;
                    rgb *= glm::vec3(atlas->rgba[o], atlas->rgba[o + 1], atlas->rgba[o + 2]) / 255.0f;
                }
                depth[idx] = z;
                color[idx] = glm::vec4(rgb, 1.0f);
            }
    }

    // 2 x 2 down (premultiplied average), then a dark outline around the shape.
    std::vector<glm::vec4> small(static_cast<size_t>(size * size));
    for (i32 y = 0; y < size; ++y)
        for (i32 x = 0; x < size; ++x)
        {
            glm::vec4 sum(0.0f);
            for (i32 dy = 0; dy < 2; ++dy)
                for (i32 dx = 0; dx < 2; ++dx) sum += color[static_cast<size_t>((y * 2 + dy) * big + x * 2 + dx)];
            small[static_cast<size_t>(y * size + x)] = sum * 0.25f;
        }
    std::vector<u8> out(static_cast<size_t>(size * size * 4), 0);
    auto alphaAt = [&](i32 x, i32 y)
    { return x < 0 || y < 0 || x >= size || y >= size ? 0.0f : small[static_cast<size_t>(y * size + x)].a; };
    for (i32 y = 0; y < size; ++y)
        for (i32 x = 0; x < size; ++x)
        {
            glm::vec4 c = small[static_cast<size_t>(y * size + x)]; // premultiplied
            const float near = std::max({alphaAt(x - 1, y), alphaAt(x + 1, y), alphaAt(x, y - 1), alphaAt(x, y + 1)});
            const float edge = std::max(0.0f, near - c.a) * 0.8f;
            const glm::vec3 ink(0.08f, 0.06f, 0.05f);
            c = glm::vec4(glm::vec3(c) + ink * edge * (1.0f - c.a), c.a + edge * (1.0f - c.a));
            const size_t o = static_cast<size_t>(y * size + x) * 4;
            if (c.a <= 0.0f) continue;
            for (int k = 0; k < 3; ++k) out[o + static_cast<size_t>(k)] = static_cast<u8>(std::clamp(c[k] / c.a * 255.0f + 0.5f, 0.0f, 255.0f));
            out[o + 3] = static_cast<u8>(std::clamp(c.a * 255.0f + 0.5f, 0.0f, 255.0f));
        }
    return out;
}

} // namespace bq::model
