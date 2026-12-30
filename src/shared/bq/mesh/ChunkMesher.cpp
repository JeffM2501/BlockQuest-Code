#include "bq/mesh/ChunkMesher.h"

#include "bq/world/VoxelShapes.h"
#include "bq/world/Water.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

namespace bq
{

namespace
{
constexpr float kS = 0.70710678f;
} // namespace

const std::array<glm::vec3, kNormalCount> kMeshNormals = {{
    {1, 0, 0},
    {-1, 0, 0},
    {0, 1, 0},
    {0, -1, 0},
    {0, 0, 1},
    {0, 0, -1},
    {kS, kS, 0},
    {-kS, kS, 0},
    {0, kS, kS},
    {0, kS, -kS},
}};

MeshInput MeshInput::fromSampler(const VoxelSampler& sampler, const BlockRegistry& blocks, ChunkCoord coord, i32 scanAbove)
{
    MeshInput in;
    in.coord = coord;
    const i32 ox = coord.x * kChunkSize, oy = coord.y * kChunkSize, oz = coord.z * kChunkSize;
    for (i32 y = -1; y <= kChunkSize; ++y)
        for (i32 z = -1; z <= kChunkSize; ++z)
            for (i32 x = -1; x <= kChunkSize; ++x) in.set(x, y, z, sampler.voxelAt(ox + x, oy + y, oz + z));
    for (i32 z = -1; z <= kChunkSize; ++z)
        for (i32 x = -1; x <= kChunkSize; ++x)
            for (i32 wy = oy + kChunkSize + scanAbove; wy >= oy - 1; --wy)
            {
                const Voxel v = sampler.voxelAt(ox + x, wy, oz + z);
                if (!v.isEmpty() && blocks.opaqueCube(v.material()))
                {
                    in.top(x, z) = wy;
                    break;
                }
            }
    return in;
}

DecodedVertex decodeVertex(MeshVertex v)
{
    DecodedVertex d;
    d.position = glm::vec3(static_cast<float>(v.a & 511u), static_cast<float>((v.a >> 9) & 511u),
                     static_cast<float>((v.a >> 18) & 511u)) *
        0.125f;
    d.normal = static_cast<int>((v.a >> 27) & 15u);
    d.material = static_cast<MaterialId>(v.b & 0xFFFu);
    d.sky = static_cast<int>((v.b >> 12) & 15u);
    d.ao = static_cast<int>((v.b >> 16) & 3u);
    const int hq = static_cast<int>((v.b >> 18) & 7u);
    d.topHeight = hq == 0 ? 4 : hq;
    d.cross = (v.b >> 21) & 1u;
    d.u = static_cast<int>((v.b >> 22) & 1u);
    d.v = static_cast<int>((v.b >> 23) & 1u);
    d.waterTop = static_cast<int>((v.b >> 24) & 255u);
    return d;
}

namespace
{

struct Builder
{
    const MeshInput& in;
    const BlockRegistry& reg;
    ChunkMesh& out;

    bool aoSolid(glm::ivec3 p) const
    {
        const Voxel v = in.at(p.x, p.y, p.z);
        return !v.isEmpty() && reg.opaqueCube(v.material());
    }
    ShapeGeom geom(glm::ivec3 p) const { return reg.occluderGeom(in.at(p.x, p.y, p.z)); }
    int sky(glm::ivec3 p) const
    {
        const i32 top = in.top(p.x, p.z);
        const i32 wy = in.coord.y * kChunkSize + p.y;
        if (wy > top) return 15;
        return std::clamp(15 - 2 * (top - wy), 0, 15);
    }
    static int aoValue(bool s1, bool s2, bool c)
    {
        if (s1 && s2) return 0;
        return 3 - (int(s1) + int(s2) + int(c));
    }
    int faceAo(glm::ivec3 nb, glm::ivec3 u, glm::ivec3 v, int su, int sv) const
    {
        return aoValue(aoSolid(nb + su * u), aoSolid(nb + sv * v), aoSolid(nb + su * u + sv * v));
    }
    // Top faces (u = z, v = x): a shaped neighbour (ramp, corner, slab) shades the corner only if
    // it stands at least half a block high at the corner they share. Otherwise the foot of every
    // ramp, which starts at ground level and rises away, cast a dark band onto the flat ground.
    int topFaceAo(glm::ivec3 nb, glm::ivec3 u, glm::ivec3 v, int su, int sv) const
    {
        const int inU = su > 0 ? 1 : 0, inV = sv > 0 ? 1 : 0; // the vertex's corner in its own cell
        auto occ = [&](glm::ivec3 q, int ku, int kv)
        {
            const Voxel w = in.at(q.x, q.y, q.z);
            if (w.isEmpty() || !reg.opaqueCube(w.material())) return false;
            return shapeGeom(w).h[static_cast<size_t>(kv + 2 * ku)] >= 2;
        };
        return aoValue(occ(nb + su * u, 1 - inU, inV), occ(nb + sv * v, inU, 1 - inV), occ(nb + su * u + sv * v, 1 - inU, 1 - inV));
    }

    int m_topHeight = 4; // quarters, applied to vertices emitted while set (side faces of partials)
    u32 m_wet = 0;       // water surface code (see wetCode), applied to vertices emitted while set
    bool m_water = false; // while set, quads go to the translucent water range
    int m_cellAxes = -1;  // >= 0: the next quad is one cell's face on axis d; mark its corners (see quad)
    std::vector<u32>& indexOut() { return m_water ? out.waterIndices : out.indices; }

    MeshVertex encode(glm::ivec3 p, int normal, int ao, int sky, MaterialId mat) const
    {
        MeshVertex v;
        v.a = static_cast<u32>(p.x) | (static_cast<u32>(p.y) << 9) | (static_cast<u32>(p.z) << 18) | (static_cast<u32>(normal) << 27);
        v.b = static_cast<u32>(mat & 0xFFFu) | (static_cast<u32>(sky) << 12) | (static_cast<u32>(ao) << 16) |
            (static_cast<u32>(m_topHeight & 7) << 18) | ((m_wet & 255u) << 24);
        return v;
    }

    // The water surface over a face that looks into cell `nb`: 0 when `nb` holds no water, else
    // 1 + the surface's height above the chunk's floor in quarter metres (the shader's caustics
    // fade with depth). Water reaching the top of the padded volume is assumed to go on up.
    u32 wetCode(glm::ivec3 nb) const
    {
        const Voxel nv = in.at(nb.x, nb.y, nb.z);
        if (!reg.liquid(nv) || reg.emissive(nv.material())) return 0;
        i32 y = nb.y;
        while (y < kChunkSize && in.at(nb.x, y + 1, nb.z).material() == nv.material()) ++y;
        const bool beyond = y == kChunkSize;
        const float surface = static_cast<float>(y) + (beyond ? 1.0f : water::topMetres(in.at(nb.x, y, nb.z), false));
        if (surface <= 0.0f) return 0;
        return static_cast<u32>(std::clamp(std::lround(surface * 4.0f) + 1, 1l, 255l));
    }

    static int closestNormal(glm::vec3 n)
    {
        int best = 0;
        float bestDot = -2.0f;
        for (int i = 0; i < kNormalCount; ++i)
        {
            const float d = glm::dot(n, kMeshNormals[static_cast<size_t>(i)]);
            if (d > bestDot)
            {
                bestDot = d;
                best = i;
            }
        }
        return best;
    }

    // Quad with outward normal index `normal`; corners in any consistent cyclic order.
    void quad(glm::ivec3 p[4], int ao[4], int normal, int skyv, MaterialId mat)
    {
        const glm::vec3 e1 = glm::vec3(p[1] - p[0]), e2 = glm::vec3(p[2] - p[0]);
        if (glm::dot(glm::cross(e1, e2), kMeshNormals[static_cast<size_t>(normal)]) < 0.0f)
        {
            std::swap(p[1], p[3]);
            std::swap(ao[1], ao[3]);
        }
        const u32 base = static_cast<u32>(out.vertices.size());
        for (int i = 0; i < 4; ++i) out.vertices.push_back(encode(p[i], normal, ao[i], skyv, mat));
        if (m_cellAxes >= 0)
        {
            // A gather node's face (never merged): which corner of the cell each vertex is, along
            // the face's two axes, in the sprite UV bits (unused when the cross bit is clear). The
            // voxel shader finds the cell's centre from them to jiggle the node being harvested.
            const int ua = (m_cellAxes + 1) % 3, va = (m_cellAxes + 2) % 3;
            const i32 u0 = std::min({p[0][ua], p[1][ua], p[2][ua], p[3][ua]});
            const i32 v0 = std::min({p[0][va], p[1][va], p[2][va], p[3][va]});
            for (int i = 0; i < 4; ++i)
                out.vertices[base + static_cast<u32>(i)].b |= (static_cast<u32>(p[i][ua] > u0) << 22) | (static_cast<u32>(p[i][va] > v0) << 23);
        }
        // Flip the split diagonal so AO interpolates without the classic anisotropy artefact.
        auto& ix = indexOut();
        if (ao[0] + ao[2] < ao[1] + ao[3])
        {
            const u32 idx[6] = {1, 2, 3, 1, 3, 0};
            for (u32 i : idx) ix.push_back(base + i);
        }
        else
        {
            const u32 idx[6] = {0, 1, 2, 0, 2, 3};
            for (u32 i : idx) ix.push_back(base + i);
        }
    }

    void tri(glm::ivec3 p[3], int ao[3], int normal, int skyv, MaterialId mat)
    {
        const glm::vec3 e1 = glm::vec3(p[1] - p[0]), e2 = glm::vec3(p[2] - p[0]);
        if (glm::dot(glm::cross(e1, e2), kMeshNormals[static_cast<size_t>(normal)]) < 0.0f)
        {
            std::swap(p[1], p[2]);
            std::swap(ao[1], ao[2]);
        }
        const u32 base = static_cast<u32>(out.vertices.size());
        for (int i = 0; i < 3; ++i) out.vertices.push_back(encode(p[i], normal, ao[i], skyv, mat));
        auto& ix = indexOut();
        for (u32 i = 0; i < 3; ++i) ix.push_back(base + i);
    }

    // ---- full cubes: greedy --------------------------------------------------------------------
    void greedy()
    {
        std::vector<u64> mask(static_cast<size_t>(kChunkSize * kChunkSize));
        for (int f = 0; f < kFaceCount; ++f)
        {
            const Face face = static_cast<Face>(f);
            const glm::ivec3 dir{kFaceDir[static_cast<size_t>(f)][0], kFaceDir[static_cast<size_t>(f)][1], kFaceDir[static_cast<size_t>(f)][2]};
            const int d = f / 2;
            const int ua = (d + 1) % 3, va = (d + 2) % 3;
            glm::ivec3 U{0}, V{0};
            U[ua] = 1;
            V[va] = 1;
            const bool positive = (f % 2) == 0;
            for (i32 s = 0; s < kChunkSize; ++s)
            {
                std::fill(mask.begin(), mask.end(), u64{0});
                bool any = false;
                for (i32 iv = 0; iv < kChunkSize; ++iv)
                    for (i32 iu = 0; iu < kChunkSize; ++iu)
                    {
                        glm::ivec3 c{0};
                        c[d] = s;
                        c[ua] = iu;
                        c[va] = iv;
                        const Voxel vx = in.at(c.x, c.y, c.z);
                        if (vx.isEmpty() || !reg.opaqueCube(vx.material())) continue;
                        const ShapeGeom g = shapeGeom(vx);
                        if (!g.isFullCube()) continue;
                        const glm::ivec3 nb = c + dir;
                        if (faceOccluded(g, face, geom(nb))) continue;
                        u64 key = 1u | (static_cast<u64>(vx.material()) << 1);
                        static constexpr int su[4] = {-1, 1, 1, -1}, sv[4] = {-1, -1, 1, 1};
                        for (int k = 0; k < 4; ++k)
                        {
                            const int a = face == Face::PosY ? topFaceAo(nb, U, V, su[k], sv[k]) : faceAo(nb, U, V, su[k], sv[k]);
                            key |= static_cast<u64>(a) << (13 + 2 * k);
                        }
                        key |= static_cast<u64>(sky(nb)) << 21;
                        key |= static_cast<u64>(wetCode(nb)) << 25;
                        if (reg.def(vx.material()).gather) key |= u64{1} << 33; // never merged (see quad)
                        mask[static_cast<size_t>(iv * kChunkSize + iu)] = key;
                        any = true;
                    }
                if (!any) continue;
                const i32 plane = s + (positive ? 1 : 0);
                for (i32 iv = 0; iv < kChunkSize; ++iv)
                    for (i32 iu = 0; iu < kChunkSize;)
                    {
                        const u64 key = mask[static_cast<size_t>(iv * kChunkSize + iu)];
                        if (!key)
                        {
                            ++iu;
                            continue;
                        }
                        const bool single = (key >> 33) & 1u;
                        i32 w = 1;
                        while (!single && iu + w < kChunkSize && mask[static_cast<size_t>(iv * kChunkSize + iu + w)] == key) ++w;
                        i32 h = 1;
                        for (; !single && iv + h < kChunkSize; ++h)
                        {
                            bool rowOk = true;
                            for (i32 k = 0; k < w; ++k)
                                if (mask[static_cast<size_t>((iv + h) * kChunkSize + iu + k)] != key)
                                {
                                    rowOk = false;
                                    break;
                                }
                            if (!rowOk) break;
                        }
                        for (i32 r = 0; r < h; ++r)
                            for (i32 k = 0; k < w; ++k) mask[static_cast<size_t>((iv + r) * kChunkSize + iu + k)] = 0;

                        glm::ivec3 p[4];
                        const i32 us[4] = {iu, iu + w, iu + w, iu}, vs[4] = {iv, iv, iv + h, iv + h};
                        int ao[4];
                        for (int k = 0; k < 4; ++k)
                        {
                            p[k] = glm::ivec3{0};
                            p[k][d] = plane * 8;
                            p[k][ua] = us[k] * 8;
                            p[k][va] = vs[k] * 8;
                            ao[k] = static_cast<int>((key >> (13 + 2 * k)) & 3u);
                        }
                        m_wet = static_cast<u32>((key >> 25) & 255u);
                        m_cellAxes = single ? d : -1;
                        quad(p, ao, f, static_cast<int>((key >> 21) & 15u), static_cast<MaterialId>((key >> 1) & 0xFFFu));
                        m_cellAxes = -1;
                        m_wet = 0;
                        iu += w;
                    }
            }
        }
    }

    // ---- partial / ramp / corner cells --------------------------------------------------------
    int topAo(glm::ivec3 c, int cx, int cz, int hq) const
    {
        const glm::ivec3 su{cx ? 1 : -1, 0, 0}, sz{0, 0, cz ? 1 : -1}, up{0, 1, 0};
        // A neighbour shades this corner only if it stands higher at the corner they share
        // (kx, kz: that corner in the neighbour). Comparing its highest point instead made a
        // row of identical ramps darken each other's low edges.
        auto occ = [&](glm::ivec3 q, int kx, int kz)
        {
            if (aoSolid(q + up)) return true;
            const Voxel w = in.at(q.x, q.y, q.z);
            if (w.isEmpty() || !reg.opaqueCube(w.material())) return false;
            return shapeGeom(w).h[static_cast<size_t>(kx + 2 * kz)] > hq;
        };
        return aoValue(occ(c + su, 1 - cx, cz), occ(c + sz, cx, 1 - cz), occ(c + su + sz, 1 - cx, 1 - cz));
    }

    void shaped(glm::ivec3 c, const ShapeGeom& g, MaterialId mat)
    {
        const glm::ivec3 base = c * 8;
        auto cornerPos = [&](int k)
        {
            return base + glm::ivec3((k & 1) * 8, g.h[static_cast<size_t>(k)] * 2, (k >> 1) * 8);
        };
        const int ownSky = sky(c);

        // Top surface: two triangles along the shape's split diagonal.
        static constexpr int mainTris[2][3] = {{0, 1, 3}, {0, 3, 2}};
        static constexpr int antiTris[2][3] = {{0, 1, 2}, {1, 3, 2}};
        const auto& tris = g.mainDiagonal ? mainTris : antiTris;
        m_wet = wetCode(c + glm::ivec3(0, 1, 0));
        for (const auto& t : tris)
        {
            if (g.h[static_cast<size_t>(t[0])] == 0 && g.h[static_cast<size_t>(t[1])] == 0 && g.h[static_cast<size_t>(t[2])] == 0) continue;
            glm::ivec3 p[3] = {cornerPos(t[0]), cornerPos(t[1]), cornerPos(t[2])};
            glm::vec3 n = glm::cross(glm::vec3(p[1] - p[0]), glm::vec3(p[2] - p[0]));
            if (n.y < 0.0f) n = -n;
            const int ni = closestNormal(glm::normalize(n));
            int ao[3];
            for (int i = 0; i < 3; ++i) ao[i] = topAo(c, t[i] & 1, t[i] >> 1, g.h[static_cast<size_t>(t[i])]);
            tri(p, ao, ni, ownSky, mat);
        }

        // Sides. Their texture is cropped from the block's top (partials show the top of the image).
        m_topHeight = std::max<int>(1, g.maxHeight());
        struct SideDef { Face face; int lowCorner, highCorner; glm::ivec3 alongEdge; };
        static const SideDef sides[4] = {
            {Face::PosX, 1, 3, {0, 0, 1}},
            {Face::NegX, 0, 2, {0, 0, 1}},
            {Face::PosZ, 2, 3, {1, 0, 0}},
            {Face::NegZ, 0, 1, {1, 0, 0}},
        };
        for (const auto& s : sides)
        {
            const int a = g.h[static_cast<size_t>(s.lowCorner)], b = g.h[static_cast<size_t>(s.highCorner)];
            if (a == 0 && b == 0) continue;
            const auto& fd = kFaceDir[static_cast<size_t>(s.face)];
            const glm::ivec3 dir{fd[0], fd[1], fd[2]};
            const glm::ivec3 nb = c + dir;
            if (faceOccluded(g, s.face, geom(nb))) continue;
            const glm::ivec3 lowBase = base + glm::ivec3((s.lowCorner & 1) * 8, 0, (s.lowCorner >> 1) * 8);
            const glm::ivec3 highBase = base + glm::ivec3((s.highCorner & 1) * 8, 0, (s.highCorner >> 1) * 8);
            const glm::ivec3 up{0, 1, 0};
            const int skyv = sky(nb);
            m_wet = wetCode(nb);
            const int aoLowBottom = faceAo(nb, s.alongEdge, up, -1, -1), aoHighBottom = faceAo(nb, s.alongEdge, up, 1, -1);
            const int aoHighTop = faceAo(nb, s.alongEdge, up, 1, 1), aoLowTop = faceAo(nb, s.alongEdge, up, -1, 1);
            if (a > 0 && b > 0)
            {
                glm::ivec3 p[4] = {lowBase, highBase, highBase + glm::ivec3(0, b * 2, 0), lowBase + glm::ivec3(0, a * 2, 0)};
                int ao[4] = {aoLowBottom, aoHighBottom, aoHighTop, aoLowTop};
                quad(p, ao, static_cast<int>(s.face), skyv, mat);
            }
            else if (a > 0)
            {
                glm::ivec3 p[3] = {lowBase, highBase, lowBase + glm::ivec3(0, a * 2, 0)};
                int ao[3] = {aoLowBottom, aoHighBottom, aoLowTop};
                tri(p, ao, static_cast<int>(s.face), skyv, mat);
            }
            else
            {
                glm::ivec3 p[3] = {lowBase, highBase, highBase + glm::ivec3(0, b * 2, 0)};
                int ao[3] = {aoLowBottom, aoHighBottom, aoHighTop};
                tri(p, ao, static_cast<int>(s.face), skyv, mat);
            }
        }

        m_topHeight = 4;
        // Bottom.
        const glm::ivec3 below = c + glm::ivec3(0, -1, 0);
        m_wet = wetCode(below);
        if (!faceOccluded(g, Face::NegY, geom(below)))
        {
            const glm::ivec3 X{1, 0, 0}, Z{0, 0, 1};
            glm::ivec3 p[4] = {base, base + glm::ivec3(8, 0, 0), base + glm::ivec3(8, 0, 8), base + glm::ivec3(0, 0, 8)};
            int ao[4] = {faceAo(below, X, Z, -1, -1), faceAo(below, X, Z, 1, -1), faceAo(below, X, Z, 1, 1), faceAo(below, X, Z, -1, 1)};
            quad(p, ao, static_cast<int>(Face::NegY), sky(below), mat);
        }
        m_wet = 0;
    }

    // ---- posts (torches, campfires) ---------------------------------------------------------
    void post(glm::ivec3 c, MaterialId mat)
    {
        const BlockDef& def = reg.def(mat);
        const i32 hw = std::clamp(static_cast<i32>(std::lround(def.postWidth * 4.0f)), 1, 4); // half width, eighths
        const i32 hh = std::clamp(static_cast<i32>(std::lround(def.postHeight * 8.0f)), 1, 8);
        const glm::ivec3 lo = c * 8 + glm::ivec3(4 - hw, 0, 4 - hw);
        const glm::ivec3 hi = c * 8 + glm::ivec3(4 + hw, hh, 4 + hw);
        const int skyv = sky(c);
        int ao[4] = {3, 3, 3, 3};
        auto box = [&](glm::ivec3 a, glm::ivec3 b, glm::ivec3 cc, glm::ivec3 d, Face f)
        {
            glm::ivec3 p[4] = {a, b, cc, d};
            int a4[4] = {ao[0], ao[1], ao[2], ao[3]};
            quad(p, a4, static_cast<int>(f), skyv, mat);
        };
        box({hi.x, lo.y, lo.z}, {hi.x, lo.y, hi.z}, {hi.x, hi.y, hi.z}, {hi.x, hi.y, lo.z}, Face::PosX);
        box({lo.x, lo.y, lo.z}, {lo.x, lo.y, hi.z}, {lo.x, hi.y, hi.z}, {lo.x, hi.y, lo.z}, Face::NegX);
        box({lo.x, hi.y, lo.z}, {hi.x, hi.y, lo.z}, {hi.x, hi.y, hi.z}, {lo.x, hi.y, hi.z}, Face::PosY);
        box({lo.x, lo.y, hi.z}, {hi.x, lo.y, hi.z}, {hi.x, hi.y, hi.z}, {lo.x, hi.y, hi.z}, Face::PosZ);
        box({lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {hi.x, hi.y, lo.z}, {lo.x, hi.y, lo.z}, Face::NegZ);
        if (reg.emissive(mat))
        {
            const glm::vec3 origin(static_cast<float>(in.coord.x * kChunkSize), static_cast<float>(in.coord.y * kChunkSize),
                static_cast<float>(in.coord.z * kChunkSize));
            out.lights.push_back({origin + glm::vec3(c) + glm::vec3(0.5f, def.postHeight + 0.15f, 0.5f), mat});
        }
    }

    // ---- cross sprites (plants): two crossed, double-sided quads -------------------------------
    bool onPartial(glm::ivec3 c) const
    {
        const Voxel below = in.at(c.x, c.y - 1, c.z);
        return !below.isEmpty() && below.shape() == VoxelShape::Partial;
    }
    void cross(glm::ivec3 c, MaterialId mat)
    {
        // A plant standing on a partial block sinks onto its top surface instead of floating.
        glm::ivec3 b = c * 8;
        if (onPartial(c)) b.y -= (3 - static_cast<int>(in.at(c.x, c.y - 1, c.z).height())) * 2;
        const int skyv = sky(c);
        const int lo = 1, hi = 7; // 1/8 m inset from the cell edges
        const glm::ivec3 diag[2][2] = {{{lo, 0, lo}, {hi, 0, hi}}, {{lo, 0, hi}, {hi, 0, lo}}};
        for (const auto& d : diag)
        {
            const glm::ivec3 p0 = b + d[0], p1 = b + d[1];
            const glm::ivec3 q[4] = {p0, p1, p1 + glm::ivec3(0, 8, 0), p0 + glm::ivec3(0, 8, 0)};
            const int us[4] = {0, 1, 1, 0}, vs[4] = {1, 1, 0, 0};
            for (int side = 0; side < 2; ++side)
            { // both windings: visible from either side
                const u32 base = static_cast<u32>(out.vertices.size());
                for (int i = 0; i < 4; ++i)
                {
                    MeshVertex v = encode(q[i], static_cast<int>(Face::PosY), 3, skyv, mat);
                    v.b |= (1u << 21) | (static_cast<u32>(us[i]) << 22) | (static_cast<u32>(vs[i]) << 23);
                    out.vertices.push_back(v);
                }
                const u32 front[6] = {0, 1, 2, 0, 2, 3}, back[6] = {0, 2, 1, 0, 3, 2};
                for (u32 i : side == 0 ? front : back) out.indices.push_back(base + i);
            }
        }
        if (reg.emissive(mat))
        {
            const glm::vec3 origin(static_cast<float>(in.coord.x * kChunkSize), static_cast<float>(in.coord.y * kChunkSize),
                static_cast<float>(in.coord.z * kChunkSize));
            out.lights.push_back({origin + glm::vec3(c) + glm::vec3(0.5f, 0.6f, 0.5f), mat});
        }
    }

    // ---- foliage: non-cube organic faceted leaf clusters -------------------------------------
    // Each exposed leaf cell emits a slightly oversized, jittered 10-vertex staggered antiprism
    // (top apex + 4 axis upper points + 4 diagonal lower points + bottom apex = 16 triangles).
    // Adjacent clusters overlap organically so canopies read as lush rounded puffs rather than cubes.
    void foliage(glm::ivec3 c, MaterialId mat)
    {
        auto isFoliage = [&](i32 dx, i32 dy, i32 dz)
        {
            const Voxel nb = in.at(c.x + dx, c.y + dy, c.z + dz);
            return !nb.isEmpty() && reg.render(nb.material()) == BlockRender::Foliage;
        };
        // Skip interior cells completely buried inside thick canopies.
        if (isFoliage(1, 0, 0) && isFoliage(-1, 0, 0) && isFoliage(0, 1, 0) && isFoliage(0, -1, 0) && isFoliage(0, 0, 1) && isFoliage(0, 0, -1))
            return;

        // Fast deterministic world-space hash per cell so chunk borders agree on jitter/scale.
        const i64 wx = static_cast<i64>(in.coord.x) * kChunkSize + c.x;
        const i64 wy = static_cast<i64>(in.coord.y) * kChunkSize + c.y;
        const i64 wz = static_cast<i64>(in.coord.z) * kChunkSize + c.z;
        u64 h = static_cast<u64>(wx) * 0x9E3779B97F4A7C15ull ^ static_cast<u64>(wy) * 0xBF58476D1CE4E5B9ull ^
            static_cast<u64>(wz) * 0x94D049BB133111EBull;
        h ^= h >> 30;
        h *= 0xBF58476D1CE4E5B9ull;
        h ^= h >> 27;
        h *= 0x94D049BB133111EBull;
        h ^= h >> 31;

        auto clampP = [](glm::ivec3 p)
        { return glm::ivec3(std::clamp(p.x, 0, 511), std::clamp(p.y, 0, 511), std::clamp(p.z, 0, 511)); };

        const i32 jx = static_cast<i32>(h % 3u) - 1;
        const i32 jy = static_cast<i32>((h >> 4) % 3u) - 1;
        const i32 jz = static_cast<i32>((h >> 8) % 3u) - 1;
        const glm::ivec3 ctr = c * 8 + glm::ivec3(4 + jx, 4 + jy, 4 + jz);

        // Oversized half-extents (1/8 m units): 1.5..2.0 m wide, 1.25..1.5 m tall.
        const i32 rx = 6 + static_cast<i32>((h >> 12) % 3u);
        const i32 rz = 6 + static_cast<i32>((h >> 16) % 3u);
        const i32 ry = 5 + static_cast<i32>((h >> 20) % 2u);
        const i32 rlx = std::max(4, rx * 2 / 3);
        const i32 rlz = std::max(4, rz * 2 / 3);
        const i32 yUp = std::max(1, ry / 2);
        const i32 yLo = -std::max(1, ry / 3);

        const glm::ivec3 top = clampP(ctr + glm::ivec3(static_cast<i32>((h >> 24) % 3u) - 1, ry, static_cast<i32>((h >> 26) % 3u) - 1));
        const glm::ivec3 bot = clampP(ctr + glm::ivec3(static_cast<i32>((h >> 28) % 3u) - 1, -ry, static_cast<i32>((h >> 30) % 3u) - 1));
        const glm::ivec3 uRing[4] = {
            clampP(ctr + glm::ivec3(0, yUp, -rz)),  // N
            clampP(ctr + glm::ivec3(rx, yUp, 0)),   // E
            clampP(ctr + glm::ivec3(0, yUp, rz)),   // S
            clampP(ctr + glm::ivec3(-rx, yUp, 0)),  // W
        };
        const glm::ivec3 lRing[4] = {
            clampP(ctr + glm::ivec3(rlx, yLo, -rlz)),  // NE
            clampP(ctr + glm::ivec3(rlx, yLo, rlz)),   // SE
            clampP(ctr + glm::ivec3(-rlx, yLo, rlz)),  // SW
            clampP(ctr + glm::ivec3(-rlx, yLo, -rlz)), // NW
        };

        const int skyv = std::max(sky(c), 9); // keep outer foliage lush instead of pitch black
        const glm::vec3 fctr(ctr);

        auto emitTri = [&](glm::ivec3 a, glm::ivec3 b, glm::ivec3 d, int aoA, int aoB, int aoD)
        {
            glm::vec3 n = glm::cross(glm::vec3(b - a), glm::vec3(d - a));
            const float lenSq = glm::dot(n, n);
            if (lenSq < 1e-4f) return;
            const glm::vec3 outDir = glm::vec3(a + b + d) * (1.0f / 3.0f) - fctr;
            if (glm::dot(n, outDir) < 0.0f)
            {
                std::swap(b, d);
                std::swap(aoB, aoD);
                n = -n;
            }
            const int ni = closestNormal(n / std::sqrt(lenSq));
            glm::ivec3 p[3] = {a, b, d};
            int ao[3] = {aoA, aoB, aoD};
            tri(p, ao, ni, skyv, mat);
        };

        for (int i = 0; i < 4; ++i)
        {
            const int next = (i + 1) & 3;
            // Upper crown cap: sunlit top.
            emitTri(top, uRing[i], uRing[next], 3, 3, 3);
            // Middle belt: interlocking angled facets.
            emitTri(uRing[i], lRing[i], uRing[next], 3, 2, 3);
            emitTri(uRing[next], lRing[i], lRing[next], 3, 2, 2);
            // Lower underside: softly shaded.
            emitTri(bot, lRing[next], lRing[i], 1, 2, 2);
        }
    }

    // ---- liquids: surfaces against air and see-through blocks, steps down to lower liquid ------
    bool sameLiquid(glm::ivec3 p, MaterialId mat) const
    {
        const Voxel v = in.at(p.x, p.y, p.z);
        return !v.isEmpty() && v.material() == mat;
    }
    bool hidesWater(glm::ivec3 p) const
    {
        const Voxel v = in.at(p.x, p.y, p.z);
        return !v.isEmpty() && reg.opaqueCube(v.material()) && shapeGeom(v).isFullCube();
    }
    // The surface's corner heights in 1/8 m (index x + 2 * z); a sloped source's low corners dip
    // to -1/8, level with the liquid a block down.
    std::array<int, 4> waterCorners(glm::ivec3 p, MaterialId mat) const
    {
        const glm::ivec3 up = p + glm::ivec3(0, 1, 0);
        return water::cornerEighths(in.at(p.x, p.y, p.z), sameLiquid(up, mat), in.at(up.x, up.y, up.z));
    }

    void liquid(glm::ivec3 c, MaterialId mat)
    {
        m_water = true;
        const size_t before = out.waterIndices.size();
        const glm::ivec3 base = c * 8;
        const std::array<int, 4> top = waterCorners(c, mat);
        // A vertex at a corner's height (the bottom chunk's dips stop at its floor).
        auto at = [&](int x, int z, int h)
        { return base + glm::ivec3(x, base.y + h < 0 ? -base.y : h, z); };
        const int skyv = sky(c);
        int ao[4] = {3, 3, 3, 3};
        const glm::ivec3 up = c + glm::ivec3(0, 1, 0);
        const bool topOpen = !sameLiquid(up, mat) && !hidesWater(up);
        if (topOpen)
        {
            if (top[0] == top[1] && top[1] == top[2] && top[2] == top[3])
            {
                glm::ivec3 p[4] = {at(0, 0, top[0]), at(8, 0, top[1]), at(8, 8, top[3]), at(0, 8, top[2])};
                quad(p, ao, static_cast<int>(Face::PosY), skyv, mat);
            }
            else
            {
                // A slope: two triangles along the shape's diagonal.
                const ShapeGeom g = shapeGeom(in.at(c.x, c.y, c.z));
                static constexpr int mainTris[2][3] = {{0, 1, 3}, {0, 3, 2}};
                static constexpr int antiTris[2][3] = {{0, 1, 2}, {1, 3, 2}};
                for (const auto& t : g.mainDiagonal ? mainTris : antiTris)
                {
                    glm::ivec3 p[3];
                    for (int i = 0; i < 3; ++i) p[i] = at((t[i] & 1) * 8, (t[i] >> 1) * 8, top[static_cast<size_t>(t[i])]);
                    glm::vec3 n = glm::cross(glm::vec3(p[1] - p[0]), glm::vec3(p[2] - p[0]));
                    if (n.y < 0.0f) n = -n;
                    tri(p, ao, closestNormal(glm::normalize(n)), skyv, mat);
                }
            }
        }
        // Sides: from the neighbour's surface (or this cell's floor) up to this one's, along the
        // shared edge. ia / ib are this cell's corners on the edge, ja / jb the neighbour's.
        struct Side { Face face; glm::ivec3 dir, a, b; int ia, ib, ja, jb; };
        static const Side sides[4] = {
            {Face::PosX, {1, 0, 0}, {8, 0, 0}, {8, 0, 8}, 1, 3, 0, 2},
            {Face::NegX, {-1, 0, 0}, {0, 0, 0}, {0, 0, 8}, 0, 2, 1, 3},
            {Face::PosZ, {0, 0, 1}, {0, 0, 8}, {8, 0, 8}, 2, 3, 0, 1},
            {Face::NegZ, {0, 0, -1}, {0, 0, 0}, {8, 0, 0}, 0, 1, 2, 3},
        };
        for (const auto& s : sides)
        {
            const glm::ivec3 nb = c + s.dir;
            int loA = 0, loB = 0;
            if (sameLiquid(nb, mat))
            {
                // A step down to lower liquid shows its face; level or higher shows nothing.
                const std::array<int, 4> n = waterCorners(nb, mat);
                loA = std::max(0, n[static_cast<size_t>(s.ja)]);
                loB = std::max(0, n[static_cast<size_t>(s.jb)]);
            }
            else if (hidesWater(nb))
            {
                continue;
            }
            const int hiA = std::max(loA, top[static_cast<size_t>(s.ia)]), hiB = std::max(loB, top[static_cast<size_t>(s.ib)]);
            if (hiA == loA && hiB == loB) continue;
            const glm::ivec3 pa = base + s.a, pb = base + s.b;
            if (hiA == loA)
            {
                glm::ivec3 p[3] = {pa + glm::ivec3(0, loA, 0), pb + glm::ivec3(0, loB, 0), pb + glm::ivec3(0, hiB, 0)};
                tri(p, ao, static_cast<int>(s.face), sky(nb), mat);
            }
            else if (hiB == loB)
            {
                glm::ivec3 p[3] = {pa + glm::ivec3(0, loA, 0), pb + glm::ivec3(0, loB, 0), pa + glm::ivec3(0, hiA, 0)};
                tri(p, ao, static_cast<int>(s.face), sky(nb), mat);
            }
            else
            {
                glm::ivec3 p[4] = {pa + glm::ivec3(0, loA, 0), pb + glm::ivec3(0, loB, 0), pb + glm::ivec3(0, hiB, 0), pa + glm::ivec3(0, hiA, 0)};
                quad(p, ao, static_cast<int>(s.face), sky(nb), mat);
            }
        }
        const glm::ivec3 down = c + glm::ivec3(0, -1, 0);
        if (!sameLiquid(down, mat) && !hidesWater(down))
        {
            glm::ivec3 p[4] = {base, base + glm::ivec3(8, 0, 0), base + glm::ivec3(8, 0, 8), base + glm::ivec3(0, 0, 8)};
            quad(p, ao, static_cast<int>(Face::NegY), skyv, mat);
        }
        m_water = false;
        if (reg.emissive(mat) && out.waterIndices.size() > before)
        {
            const glm::vec3 origin(static_cast<float>(in.coord.x * kChunkSize), static_cast<float>(in.coord.y * kChunkSize),
                static_cast<float>(in.coord.z * kChunkSize));
            const float lightY = topOpen ? water::topMetres(in.at(c.x, c.y, c.z), false) + 0.25f : 0.5f;
            out.lights.push_back({origin + glm::vec3(c) + glm::vec3(0.5f, lightY, 0.5f), mat});
        }
    }

    // ---- gather nodes with a model: note the faces open to the air ----------------------------
    void node(glm::ivec3 c, const ShapeGeom& g, MaterialId mat)
    {
        MeshNode n;
        for (int f = 0; f < kFaceCount; ++f)
        {
            const glm::ivec3 nb = c + glm::ivec3(kFaceDir[static_cast<size_t>(f)][0], kFaceDir[static_cast<size_t>(f)][1], kFaceDir[static_cast<size_t>(f)][2]);
            // Covered by a full opaque block (or a shape that fills that side): nothing shows.
            if (faceOccluded(g, static_cast<Face>(f), geom(nb))) continue;
            n.faces |= static_cast<u8>(1u << f);
            n.sky[static_cast<size_t>(f)] = static_cast<u8>(sky(nb));
        }
        if (!n.faces) return;
        n.cell = glm::ivec3(in.coord.x * kChunkSize, in.coord.y * kChunkSize, in.coord.z * kChunkSize) + c;
        n.material = mat;
        out.nodes.push_back(n);
    }

    // ---- model blocks: where they stand, which way they face and what they join -------------
    void modelBlock(glm::ivec3 c, Voxel v)
    {
        const BlockDef& d = reg.def(v.material());
        MeshNode n;
        n.modelBlock = true;
        n.cell = glm::ivec3(in.coord.x * kChunkSize, in.coord.y * kChunkSize, in.coord.z * kChunkSize) + c;
        n.material = v.material();
        n.orient = v.orientation();
        n.sky[0] = static_cast<u8>(sky(c));
        if (!d.connectModel.empty())
        {
            constexpr std::array<glm::ivec3, 4> kSide = {glm::ivec3(0, 0, -1), glm::ivec3(1, 0, 0), glm::ivec3(0, 0, 1), glm::ivec3(-1, 0, 0)};
            for (u32 s = 0; s < 4; ++s)
            {
                const glm::ivec3 p = c + kSide[s];
                const Voxel w = in.at(p.x, p.y, p.z);
                if (w.isEmpty()) continue;
                const BlockDef& o = reg.def(w.material());
                const bool joins = (o.render == BlockRender::Model && !o.connectGroup.empty() && o.connectGroup == d.connectGroup) ||
                    (d.connectSolid && o.solid && reg.opaqueCube(w.material()) && shapeGeom(w).isFullCube());
                if (joins) n.connect |= static_cast<u8>(1u << s);
            }
        }
        out.nodes.push_back(n);
        if (reg.emissive(v.material()))
        {
            const glm::vec3 origin(static_cast<float>(in.coord.x * kChunkSize), static_cast<float>(in.coord.y * kChunkSize),
                static_cast<float>(in.coord.z * kChunkSize));
            out.lights.push_back({origin + glm::vec3(c) + glm::vec3(0.5f, 0.5f, 0.5f), v.material()});
        }
    }

    void cells()
    {
        for (i32 y = 0; y < kChunkSize; ++y)
            for (i32 z = 0; z < kChunkSize; ++z)
                for (i32 x = 0; x < kChunkSize; ++x)
                {
                    const Voxel v = in.at(x, y, z);
                    if (v.isEmpty()) continue;
                    const BlockRender r = reg.render(v.material());
                    if (reg.hasParticles(v.material()))
                    {
                        const bool buriedLiquid = r == BlockRender::Liquid && (sameLiquid({x, y + 1, z}, v.material()) || hidesWater({x, y + 1, z}));
                        if (!buriedLiquid)
                        {
                            const BlockDef& def = reg.def(v.material());
                            const glm::vec3 origin(static_cast<float>(in.coord.x * kChunkSize), static_cast<float>(in.coord.y * kChunkSize),
                                static_cast<float>(in.coord.z * kChunkSize));
                            const float yOff = r == BlockRender::Liquid ? water::topMetres(v, false) : def.particles->offset[1];
                            const glm::vec3 pos = origin + glm::vec3(static_cast<float>(x) + 0.5f + def.particles->offset[0], static_cast<float>(y) + yOff, static_cast<float>(z) + 0.5f + def.particles->offset[2]);
                            out.particles.push_back({pos, v.material()});
                        }
                    }
                    if (r == BlockRender::Post)
                    {
                        post({x, y, z}, v.material());
                    }
                    else if (r == BlockRender::Cross)
                    {
                        // Positions are unsigned, so a plant can't sink below its chunk's floor:
                        // the chunk below, which holds the partial block, draws that one.
                        if (y > 0 || !onPartial({x, y, z})) cross({x, y, z}, v.material());
                    }
                    else if (r == BlockRender::Liquid)
                    {
                        liquid({x, y, z}, v.material());
                    }
                    else if (r == BlockRender::Model)
                    {
                        modelBlock({x, y, z}, v);
                    }
                    else if (r == BlockRender::Foliage)
                    {
                        foliage({x, y, z}, v.material());
                    }
                    else if (r == BlockRender::Cube)
                    {
                        const ShapeGeom g = shapeGeom(v);
                        if (y == kChunkSize - 1 && v.shape() == VoxelShape::Partial)
                            if (const Voxel above = in.at(x, y + 1, z); !above.isEmpty() && reg.render(above.material()) == BlockRender::Cross)
                                cross({x, y + 1, z}, above.material());
                        if (!g.isFullCube()) shaped({x, y, z}, g, v.material());
                        else if (reg.nodeModel(v.material())) node({x, y, z}, g, v.material());
                    }
                }
    }
};

} // namespace

ChunkMesh meshChunk(const MeshInput& input, const BlockRegistry& blocks)
{
    ChunkMesh mesh;
    // Fast exit: nothing but air in the chunk.
    bool anySolid = false;
    for (i32 y = 0; y < kChunkSize && !anySolid; ++y)
        for (i32 z = 0; z < kChunkSize && !anySolid; ++z)
            for (i32 x = 0; x < kChunkSize; ++x)
                if (!input.at(x, y, z).isEmpty())
                {
                    anySolid = true;
                    break;
                }
    if (!anySolid) return mesh;

    Builder b{input, blocks, mesh};
    b.greedy();
    b.cells();
    return mesh;
}

} // namespace bq
