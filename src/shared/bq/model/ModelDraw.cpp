#include "bq/model/ModelDraw.h"

#include "bq/core/Log.h"
#include "bq/vfs/Vfs.h"

#include <glm/matrix.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>

namespace bq::model
{

namespace
{

constexpr std::array<glm::vec3, kFaceCount> kFaceNormals = {glm::vec3(1, 0, 0), glm::vec3(-1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, -1, 0),
    glm::vec3(0, 0, 1), glm::vec3(0, 0, -1)};

struct Builder
{
    PrimitiveMesh m;
    PrimVertex vertex(glm::vec3 p, glm::vec3 n, u32 face) const
    {
        glm::vec3 r, d;
        faceAxes(face, r, d);
        PrimVertex v;
        v.pos = p;
        v.normal = glm::normalize(n);
        v.uv = glm::clamp(glm::vec2(glm::dot(p, r) + 0.5f, glm::dot(p, d) + 0.5f), glm::vec2(0.0f), glm::vec2(1.0f));
        v.face = face;
        return v;
    }
    // A triangle, wound counter-clockwise around `outward`.
    void tri(PrimVertex a, PrimVertex b, PrimVertex c, glm::vec3 outward)
    {
        if (glm::dot(glm::cross(b.pos - a.pos, c.pos - a.pos), outward) < 0.0f) std::swap(b, c);
        const u16 base = static_cast<u16>(m.vertices.size());
        m.vertices.push_back(a);
        m.vertices.push_back(b);
        m.vertices.push_back(c);
        m.indices.insert(m.indices.end(), {base, static_cast<u16>(base + 1), static_cast<u16>(base + 2)});
    }
    // A planar quad (corners in order around it) with one face and flat normal.
    void quad(glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, glm::vec3 n, u32 face)
    {
        tri(vertex(a, n, face), vertex(b, n, face), vertex(c, n, face), n);
        tri(vertex(a, n, face), vertex(c, n, face), vertex(d, n, face), n);
    }
};

void box(Builder& b)
{
    for (u32 f = 0; f < kFaceCount; ++f)
    {
        const glm::vec3 n = kFaceNormals[f];
        glm::vec3 r, d;
        faceAxes(f, r, d);
        const glm::vec3 c = n * 0.5f;
        b.quad(c - r * 0.5f - d * 0.5f, c + r * 0.5f - d * 0.5f, c + r * 0.5f + d * 0.5f, c - r * 0.5f + d * 0.5f, n, f);
    }
}

void wedge(Builder& b)
{
    const float h = 0.5f;
    // Bottom, back (-Z), slope (+Y), and the two triangular sides.
    b.quad({-h, -h, -h}, {h, -h, -h}, {h, -h, h}, {-h, -h, h}, {0, -1, 0}, 3);
    b.quad({-h, -h, -h}, {h, -h, -h}, {h, h, -h}, {-h, h, -h}, {0, 0, -1}, 5);
    const glm::vec3 sn = glm::normalize(glm::vec3(0, 1, 1));
    b.quad({-h, h, -h}, {h, h, -h}, {h, -h, h}, {-h, -h, h}, sn, 2);
    for (int s = 0; s < 2; ++s)
    {
        const float x = s == 0 ? h : -h;
        const glm::vec3 n(s == 0 ? 1.0f : -1.0f, 0.0f, 0.0f);
        const u32 f = s == 0 ? 0u : 1u;
        b.tri(b.vertex({x, -h, -h}, n, f), b.vertex({x, h, -h}, n, f), b.vertex({x, -h, h}, n, f), n);
    }
}

void cylinder(Builder& b, int seg)
{
    const float h = 0.5f;
    auto at = [&](int i)
    {
        const float a = glm::two_pi<float>() * static_cast<float>(i) / static_cast<float>(seg);
        return glm::vec2(std::sin(a), -std::cos(a)) * 0.5f; // starts north, turns east
    };
    for (int i = 0; i < seg; ++i)
    {
        const glm::vec2 p0 = at(i), p1 = at(i + 1);
        const glm::vec3 n0 = glm::vec3(p0.x, 0, p0.y), n1 = glm::vec3(p1.x, 0, p1.y);
        const glm::vec3 mid = glm::normalize(n0 + n1);
        const u32 f = dominantFace(mid);
        b.tri(b.vertex({p0.x, -h, p0.y}, n0, f), b.vertex({p1.x, -h, p1.y}, n1, f), b.vertex({p1.x, h, p1.y}, n1, f), mid);
        b.tri(b.vertex({p0.x, -h, p0.y}, n0, f), b.vertex({p1.x, h, p1.y}, n1, f), b.vertex({p0.x, h, p0.y}, n0, f), mid);
        b.tri(b.vertex({0, h, 0}, {0, 1, 0}, 2), b.vertex({p0.x, h, p0.y}, {0, 1, 0}, 2), b.vertex({p1.x, h, p1.y}, {0, 1, 0}, 2), {0, 1, 0});
        b.tri(b.vertex({0, -h, 0}, {0, -1, 0}, 3), b.vertex({p0.x, -h, p0.y}, {0, -1, 0}, 3), b.vertex({p1.x, -h, p1.y}, {0, -1, 0}, 3), {0, -1, 0});
    }
}

void sphere(Builder& b, int seg)
{
    const int rings = std::max(2, seg / 2);
    auto at = [&](int i, int r)
    {
        const float a = glm::two_pi<float>() * static_cast<float>(i) / static_cast<float>(seg);
        const float t = glm::pi<float>() * static_cast<float>(r) / static_cast<float>(rings);
        return glm::vec3(std::sin(t) * std::sin(a), std::cos(t), -std::sin(t) * std::cos(a)) * 0.5f;
    };
    for (int r = 0; r < rings; ++r)
        for (int i = 0; i < seg; ++i)
        {
            const glm::vec3 a = at(i, r), c = at(i + 1, r), d = at(i, r + 1), e = at(i + 1, r + 1);
            const glm::vec3 mid = glm::normalize(a + c + d + e);
            const u32 f = dominantFace(mid);
            if (r > 0) b.tri(b.vertex(a, a, f), b.vertex(c, c, f), b.vertex(e, e, f), mid);
            if (r < rings - 1) b.tri(b.vertex(a, a, f), b.vertex(e, e, f), b.vertex(d, d, f), mid);
        }
}

void plane(Builder& b)
{
    const float h = 0.5f;
    // Front (+Y, face 2) and back (-Y, face 3) share the exact same UV at every (x, 0, z) point
    // so double-sided alpha-cutout textures (hair, fur, leaves) align pixel-for-pixel.
    b.quad({-h, 0, -h}, {h, 0, -h}, {h, 0, h}, {-h, 0, h}, {0, 1, 0}, 2);
    auto backVert = [](glm::vec3 p)
    {
        PrimVertex v;
        v.pos = p;
        v.normal = {0.0f, -1.0f, 0.0f};
        v.uv = glm::clamp(glm::vec2(p.x + 0.5f, p.z + 0.5f), glm::vec2(0.0f), glm::vec2(1.0f));
        v.face = 3;
        return v;
    };
    const glm::vec3 bn(0.0f, -1.0f, 0.0f);
    b.tri(backVert({-h, 0, -h}), backVert({h, 0, -h}), backVert({h, 0, h}), bn);
    b.tri(backVert({-h, 0, -h}), backVert({h, 0, h}), backVert({-h, 0, h}), bn);
}

u32 packColor(u32 c, u32 tint)
{
    if (tint == 0xFFFFFFFFu) return c;
    u32 out = 0;
    for (int s = 24; s >= 0; s -= 8)
    {
        const u32 a = (c >> s) & 0xFFu, t = (tint >> s) & 0xFFu;
        out |= ((a * t + 127u) / 255u) << s;
    }
    return out;
}

} // namespace

u32 dominantFace(const glm::vec3& n)
{
    const glm::vec3 a = glm::abs(n);
    if (a.x >= a.y && a.x >= a.z) return n.x >= 0.0f ? 0u : 1u;
    if (a.y >= a.z) return n.y >= 0.0f ? 2u : 3u;
    return n.z >= 0.0f ? 4u : 5u;
}

void faceAxes(u32 face, glm::vec3& right, glm::vec3& down)
{
    switch (face)
    {
        case 0: right = {0, 0, -1}, down = {0, -1, 0}; break; // +X, seen from the east
        case 1: right = {0, 0, 1}, down = {0, -1, 0}; break;
        case 2: right = {1, 0, 0}, down = {0, 0, 1}; break; // top: north up
        case 3: right = {1, 0, 0}, down = {0, 0, -1}; break;
        case 4: right = {1, 0, 0}, down = {0, -1, 0}; break; // +Z, seen from the south
        default: right = {-1, 0, 0}, down = {0, -1, 0}; break;
    }
}

PrimitiveMesh buildPrimitiveMesh(Primitive p, u8 segments)
{
    Builder b;
    const int seg = std::clamp<int>(segments, 3, 64);
    switch (p)
    {
        case Primitive::Box: box(b); break;
        case Primitive::Wedge: wedge(b); break;
        case Primitive::Cylinder: cylinder(b, seg); break;
        case Primitive::Sphere: sphere(b, seg); break;
        case Primitive::Plane: plane(b); break;
        default: break;
    }
    return std::move(b.m);
}

// ---- atlas --------------------------------------------------------------------------------------

std::optional<ModelAtlas> packModelTextures(std::vector<TileImage> images, i32 maxSize, std::string* error)
{
    ModelAtlas a;
    std::erase_if(images, [&](const TileImage& img)
    {
        const bool ok = (img.width == 16 && img.height == 16) || (img.width == 32 && img.height == 32);
        if (!ok) a.warnings.push_back(std::format("textures/models/{}: {} x {} (must be 16 x 16 or 32 x 32), skipped", img.id, img.width, img.height));
        return !ok;
    });
    std::sort(images.begin(), images.end(), [](const TileImage& x, const TileImage& y)
    { return x.id < y.id; });
    const i32 n = std::max<i32>(1, static_cast<i32>(images.size()));
    const i32 cols = static_cast<i32>(std::ceil(std::sqrt(static_cast<double>(n))));
    i32 size = 64;
    while (size < cols * kModelTexSlot) size *= 2;
    if (size > maxSize)
    {
        if (error) *error = std::format("{} model textures need a {} px atlas (max {})", images.size(), size, maxSize);
        return std::nullopt;
    }
    const i32 perRow = size / kModelTexSlot;
    a.size = size;
    a.rgba.assign(static_cast<size_t>(size) * static_cast<size_t>(size) * 4, 0);
    for (size_t i = 0; i < images.size(); ++i)
    {
        const auto& img = images[i];
        const i32 sx = static_cast<i32>(i) % perRow * kModelTexSlot, sy = static_cast<i32>(i) / perRow * kModelTexSlot;
        const i32 scale = kModelTexMax / img.width;
        // The image doubled to 32 x 32 if needed, its edge pixels extruded into the gutter.
        for (i32 y = -kModelTexGutter; y < kModelTexMax + kModelTexGutter; ++y)
            for (i32 x = -kModelTexGutter; x < kModelTexMax + kModelTexGutter; ++x)
            {
                const i32 ix = std::clamp(x, 0, kModelTexMax - 1) / scale, iy = std::clamp(y, 0, kModelTexMax - 1) / scale;
                const u8* src = &img.rgba[static_cast<size_t>((iy * img.width + ix) * 4)];
                u8* dst = &a.rgba[static_cast<size_t>(((sy + kModelTexGutter + y) * size + sx + kModelTexGutter + x) * 4)];
                std::memcpy(dst, src, 4);
            }
        const float inv = 1.0f / static_cast<float>(size);
        a.rects[img.id] = glm::vec4(static_cast<float>(sx + kModelTexGutter) * inv, static_cast<float>(sy + kModelTexGutter) * inv,
            static_cast<float>(kModelTexMax) * inv, static_cast<float>(kModelTexMax) * inv);
    }
    return a;
}

std::optional<ModelAtlas> buildModelAtlas(const vfs::Vfs& vfs, i32 maxSize, std::string* error)
{
    std::vector<TileImage> images;
    std::vector<std::string> warnings;
    const std::string root = "assets:/textures/models/";
    for (const auto& path : vfs.list("assets:/textures/models"))
    {
        if (!path.ends_with(".png") || !path.starts_with(root)) continue;
        if (path.starts_with("assets:/textures/models/layers/")) continue; // loaded by LayerLibrary, not static ModelAtlas
        const std::string id = path.substr(root.size(), path.size() - root.size() - 4);
        std::string err;
        auto bytes = vfs.read(path);
        auto img = bytes ? decodePng(*bytes, id, &err) : std::nullopt;
        if (!img)
        {
            warnings.push_back(path + ": " + err);
            continue;
        }
        images.push_back(std::move(*img));
    }
    auto atlas = packModelTextures(std::move(images), maxSize, error);
    if (atlas) atlas->warnings.insert(atlas->warnings.end(), warnings.begin(), warnings.end());
    return atlas;
}

namespace
{

u32 crc32(const u8* data, size_t n, u32 crc = 0)
{
    static const auto table = []
    {
        std::array<u32, 256> t{};
        for (u32 i = 0; i < 256; ++i)
        {
            u32 c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    crc = ~crc;
    for (size_t i = 0; i < n; ++i) crc = table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    return ~crc;
}

void be32(std::vector<u8>& out, u32 v)
{
    for (int s = 24; s >= 0; s -= 8) out.push_back(static_cast<u8>(v >> s));
}

void chunk(std::vector<u8>& out, const char* type, const std::vector<u8>& data)
{
    be32(out, static_cast<u32>(data.size()));
    const size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    be32(out, crc32(out.data() + start, out.size() - start));
}

} // namespace

std::vector<u8> encodePng(i32 w, i32 h, std::span<const u8> rgba)
{
    std::vector<u8> out = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::vector<u8> ihdr;
    be32(ihdr, static_cast<u32>(w));
    be32(ihdr, static_cast<u32>(h));
    ihdr.insert(ihdr.end(), {8, 6, 0, 0, 0}); // 8-bit RGBA
    chunk(out, "IHDR", ihdr);

    // Raw scanlines (filter 0) in stored deflate blocks, with the zlib header and Adler-32.
    std::vector<u8> raw;
    raw.reserve(static_cast<size_t>(h) * (static_cast<size_t>(w) * 4 + 1));
    for (i32 y = 0; y < h; ++y)
    {
        raw.push_back(0);
        const u8* row = rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4;
        raw.insert(raw.end(), row, row + static_cast<size_t>(w) * 4);
    }
    std::vector<u8> z = {0x78, 0x01};
    for (size_t pos = 0; pos < raw.size() || pos == 0;)
    {
        const size_t len = std::min<size_t>(65535, raw.size() - pos);
        const bool last = pos + len >= raw.size();
        z.push_back(last ? 1 : 0);
        z.push_back(static_cast<u8>(len & 0xFF));
        z.push_back(static_cast<u8>(len >> 8));
        z.push_back(static_cast<u8>(~len & 0xFF));
        z.push_back(static_cast<u8>((~len >> 8) & 0xFF));
        z.insert(z.end(), raw.begin() + static_cast<std::ptrdiff_t>(pos), raw.begin() + static_cast<std::ptrdiff_t>(pos + len));
        pos += len;
        if (last) break;
    }
    u32 s1 = 1, s2 = 0;
    for (u8 c : raw)
    {
        s1 = (s1 + c) % 65521u;
        s2 = (s2 + s1) % 65521u;
    }
    be32(z, (s2 << 16) | s1);
    chunk(out, "IDAT", z);
    chunk(out, "IEND", {});
    return out;
}

// ---- instances ----------------------------------------------------------------------------------

void appendModel(ModelDrawList& out, const Model& m, const std::vector<glm::mat4>& mats, const glm::mat4& world,
    const std::array<u32, kMaterialSlotCount>& slotColors, const ModelAtlas* atlas, u32 tint, std::span<const u8> only,
    std::span<const FaceOverride> overrides)
{
    for (size_t i = 0; i < m.nodes.size() && i < mats.size(); ++i)
    {
        const ModelNode& n = m.nodes[i];
        if (n.primitive == Primitive::None) continue;
        if (!only.empty() && (i >= only.size() || !only[i])) continue;
        ModelDraw d;
        d.mesh = meshKey(n.primitive, n.segments);
        const glm::mat4 w = world * primitiveMatrix(n, mats[i]);
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 4; ++c) d.inst.rows[r][c] = w[c][r];
        for (size_t f = 0; f < kFaceCount; ++f)
        {
            const u32 base = n.slot == MaterialSlot::Fixed ? n.faceColor[f] : slotColors[static_cast<size_t>(n.slot)];
            d.inst.faceColor[f] = packColor(base, tint);
        }
        d.inst.texBase = 0;
        d.inst.texFlags = 0;
        if (atlas || !overrides.empty())
        {
            std::array<glm::vec4, kFaceCount> rects{};
            u32 flags = 0;
            for (size_t f = 0; f < kFaceCount; ++f)
            {
                const FaceOverride* ov = nullptr;
                for (const auto& candidate : overrides)
                    if (candidate.face == f && candidate.nodeName == n.name)
                    {
                        ov = &candidate;
                        break;
                    }
                if (ov)
                {
                    rects[f] = ov->uvRect;
                    flags |= 1u << f;
                    if (ov->compositeAtlas) flags |= 1u << (kTexFlagCompositeBase + f);
                    if (ov->bakeColorWhite) d.inst.faceColor[f] = packColor(0xFFFFFFFFu, tint);
                    continue;
                }
                if (!atlas) continue;
                const FaceTexture& t = n.faceTexture[f];
                if (t.texture < 0 || static_cast<size_t>(t.texture) >= m.textures.size()) continue;
                auto it = atlas->rects.find(m.textures[static_cast<size_t>(t.texture)]);
                if (it == atlas->rects.end()) continue;
                const glm::vec4 r = it->second;
                rects[f] = glm::vec4(r.x + t.uv.x * r.z, r.y + t.uv.y * r.w, t.uv.z * r.z, t.uv.w * r.w);
                flags |= 1u << f;
                flags |= static_cast<u32>(t.rotation & 3u) << (8 + 2 * f);
            }
            // A plane's back (-Y, face 3) mirrors its front (+Y, face 2) texture automatically when
            // left unset, so double-sided cutout cards don't draw a solid untextured back face.
            if (n.primitive == Primitive::Plane && (flags & (1u << 2)) != 0u && (flags & (1u << 3)) == 0u)
            {
                rects[3] = rects[2];
                flags |= 1u << 3;
                flags |= ((flags >> (8 + 2 * 2)) & 3u) << (8 + 2 * 3);
                if ((flags & (1u << (kTexFlagCompositeBase + 2))) != 0u) flags |= 1u << (kTexFlagCompositeBase + 3);
            }
            if (flags)
            {
                d.inst.texBase = static_cast<u32>(out.faceRects.size());
                d.inst.texFlags = flags;
                out.faceRects.insert(out.faceRects.end(), rects.begin(), rects.end());
            }
        }
        out.draws.push_back(d);
    }
}

// ---- picking ------------------------------------------------------------------------------------

float rayUnitBox(const glm::mat4& m, glm::vec3 origin, glm::vec3 dir)
{
    const glm::mat4 inv = glm::inverse(m);
    const glm::vec3 lo = glm::vec3(inv * glm::vec4(origin, 1.0f)), ld = glm::vec3(inv * glm::vec4(dir, 0.0f));
    float t0 = 0.0f, t1 = 1e30f;
    for (int i = 0; i < 3; ++i)
    {
        if (std::abs(ld[i]) < 1e-9f)
        {
            if (lo[i] < -0.5f || lo[i] > 0.5f) return -1.0f;
            continue;
        }
        float a = (-0.5f - lo[i]) / ld[i], b = (0.5f - lo[i]) / ld[i];
        if (a > b) std::swap(a, b);
        t0 = std::max(t0, a);
        t1 = std::min(t1, b);
        if (t0 > t1) return -1.0f;
    }
    return t0;
}

float rayUnitPlane(const glm::mat4& m, glm::vec3 origin, glm::vec3 dir)
{
    // Intersect directly with the transformed XZ quad so flat planes (size.y == 0) pick cleanly.
    const glm::vec3 c(m[3]), ax(m[0]), az(m[2]);
    const glm::vec3 n = glm::cross(az, ax);
    if (glm::dot(n, n) < 1e-12f) return -1.0f;
    const float denom = glm::dot(dir, n);
    if (std::abs(denom) < 1e-8f) return -1.0f;
    const float t = glm::dot(c - origin, n) / denom;
    if (t < 0.0f) return -1.0f;
    const glm::vec3 p = origin + dir * t - c;
    const float dxx = glm::dot(ax, ax), dzz = glm::dot(az, az), dxz = glm::dot(ax, az);
    const float det = dxx * dzz - dxz * dxz;
    if (std::abs(det) < 1e-12f) return -1.0f;
    const float px = glm::dot(p, ax), pz = glm::dot(p, az);
    const float u = (px * dzz - pz * dxz) / det;
    const float v = (pz * dxx - px * dxz) / det;
    return (std::abs(u) <= 0.5f && std::abs(v) <= 0.5f) ? t : -1.0f;
}

i32 pickPrimitive(const Model& m, const std::vector<glm::mat4>& nodeMats, glm::vec3 origin, glm::vec3 dir)
{
    i32 best = -1;
    float bestT = 1e30f;
    for (size_t i = 0; i < m.nodes.size() && i < nodeMats.size(); ++i)
    {
        if (m.nodes[i].primitive == Primitive::None) continue;
        const glm::mat4 pm = primitiveMatrix(m.nodes[i], nodeMats[i]);
        const float t = m.nodes[i].primitive == Primitive::Plane ? rayUnitPlane(pm, origin, dir) : rayUnitBox(pm, origin, dir);
        if (t >= 0.0f && t < bestT)
        {
            bestT = t;
            best = static_cast<i32>(i);
        }
    }
    return best;
}

} // namespace bq::model
