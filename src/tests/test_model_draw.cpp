#include <doctest.h>

#include "bq/model/ModelDraw.h"
#include "bq/vfs/AssetSystem.h"

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>

using namespace bq;
using namespace bq::model;

namespace
{

// Every triangle winds counter-clockwise around its vertices' normals (outward), and every
// vertex stays inside the unit box.
void checkMesh(const PrimitiveMesh& m, const char* what)
{
    INFO(what);
    REQUIRE(!m.indices.empty());
    REQUIRE(m.indices.size() % 3 == 0);
    for (const auto& v : m.vertices)
    {
        CHECK(glm::all(glm::lessThanEqual(glm::abs(v.pos), glm::vec3(0.5001f))));
        CHECK(glm::length(v.normal) == doctest::Approx(1.0f).epsilon(0.001));
        CHECK(v.face < kFaceCount);
        CHECK(v.uv.x >= 0.0f);
        CHECK(v.uv.y <= 1.0f);
    }
    for (size_t i = 0; i < m.indices.size(); i += 3)
    {
        const auto& a = m.vertices[m.indices[i]];
        const auto& b = m.vertices[m.indices[i + 1]];
        const auto& c = m.vertices[m.indices[i + 2]];
        const glm::vec3 n = glm::cross(b.pos - a.pos, c.pos - a.pos);
        CHECK(glm::dot(n, a.normal + b.normal + c.normal) > 0.0f);
        CHECK(a.face == b.face);
        CHECK(b.face == c.face);
    }
}

} // namespace

TEST_CASE("Primitive meshes are closed-ish, outward-wound and use the six faces")
{
    const auto box = buildPrimitiveMesh(Primitive::Box, 0);
    checkMesh(box, "box");
    CHECK(box.indices.size() == 36);
    // Each face's quad has its own colour slot and spans its texture.
    for (const auto& v : box.vertices) CHECK(dominantFace(v.normal) == v.face);

    const auto wedge = buildPrimitiveMesh(Primitive::Wedge, 0);
    checkMesh(wedge, "wedge");
    CHECK(wedge.indices.size() == 3 * 8);
    // Full height at -Z, nothing at +Z.
    for (const auto& v : wedge.vertices)
        if (v.pos.z > 0.49f) CHECK(v.pos.y == doctest::Approx(-0.5f));

    const auto cyl = buildPrimitiveMesh(Primitive::Cylinder, 8);
    checkMesh(cyl, "cylinder");
    CHECK(cyl.indices.size() == 3 * 4 * 8);
    CHECK(buildPrimitiveMesh(Primitive::Cylinder, 2).indices.size() == 3 * 4 * 3); // clamped to 3 sides

    const auto sph = buildPrimitiveMesh(Primitive::Sphere, 12);
    checkMesh(sph, "sphere");
    const auto plane = buildPrimitiveMesh(Primitive::Plane, 0);
    checkMesh(plane, "plane");
    CHECK(plane.indices.size() == 12); // both sides
    const auto triPyr = buildPrimitiveMesh(Primitive::TriPyramid, 0);
    checkMesh(triPyr, "tri_pyramid");
    CHECK(triPyr.indices.size() == 12); // 1 base + 3 sides
    const auto pyr = buildPrimitiveMesh(Primitive::Pyramid, 0);
    checkMesh(pyr, "pyramid");
    CHECK(pyr.indices.size() == 18); // 2 base + 4 sides
    const auto halfCyl = buildPrimitiveMesh(Primitive::HalfCylinder, 8);
    checkMesh(halfCyl, "half_cylinder");
    CHECK(halfCyl.indices.size() == (4 * 8 + 2) * 3); // arc + caps + flat cut
    const auto coneMesh = buildPrimitiveMesh(Primitive::Cone, 8);
    checkMesh(coneMesh, "cone");
    CHECK(coneMesh.indices.size() == 3 * 2 * 8); // side + base cap
    const auto ring4 = buildPrimitiveMesh(Primitive::Ring4, 50);
    checkMesh(ring4, "ring_4");
    CHECK(ring4.indices.size() == 3 * 8 * 4);
    const auto ring6 = buildPrimitiveMesh(Primitive::Ring6, 40);
    checkMesh(ring6, "ring_6");
    CHECK(ring6.indices.size() == 3 * 8 * 6);
    const auto ring8 = buildPrimitiveMesh(Primitive::Ring8, 60);
    checkMesh(ring8, "ring_8");
    CHECK(ring8.indices.size() == 3 * 8 * 8);
    // Ring4 has outer corners at (+-0.5, +-0.5) and inner corners scaled by inner ratio (0.5 -> +-0.25).
    for (const auto& v : ring4.vertices)
    {
        const float maxXZ = std::max(std::abs(v.pos.x), std::abs(v.pos.z));
        CHECK((maxXZ == doctest::Approx(0.5f) || maxXZ == doctest::Approx(0.25f)));
    }
    CHECK(buildPrimitiveMesh(Primitive::None, 0).indices.empty());

    CHECK(meshKey(Primitive::Box, 12) == meshKey(Primitive::Box, 30));
    CHECK(meshKey(Primitive::TriPyramid, 12) == meshKey(Primitive::TriPyramid, 30));
    CHECK(meshKey(Primitive::Pyramid, 12) == meshKey(Primitive::Pyramid, 30));
    CHECK(meshKey(Primitive::Cylinder, 12) != meshKey(Primitive::Cylinder, 16));
    CHECK(meshKey(Primitive::HalfCylinder, 12) != meshKey(Primitive::HalfCylinder, 16));
    CHECK(meshKey(Primitive::Cone, 12) != meshKey(Primitive::Cone, 16));
    CHECK(meshKey(Primitive::Ring4, 30) != meshKey(Primitive::Ring4, 60));
    CHECK(meshKey(Primitive::Ring6, 30) != meshKey(Primitive::Ring6, 60));
    CHECK(meshKey(Primitive::Ring8, 30) != meshKey(Primitive::Ring8, 60));
}

TEST_CASE("Face texture axes read left to right and top to bottom from outside")
{
    for (u32 f = 0; f < kFaceCount; ++f)
    {
        glm::vec3 r, d;
        faceAxes(f, r, d);
        // right x down points into the face for a right-handed view from outside.
        const glm::vec3 n = glm::cross(r, d);
        CHECK(dominantFace(-n) == f);
    }
    // The box's +Z face: its top-left corner is (-x, +y).
    const auto box = buildPrimitiveMesh(Primitive::Box, 0);
    for (const auto& v : box.vertices)
        if (v.face == 4 && v.uv.x < 0.01f && v.uv.y < 0.01f) CHECK((v.pos.x < 0.0f && v.pos.y > 0.0f));
}

TEST_CASE("Model draw list: world matrices, slot colours, tint and face textures")
{
    Model m;
    m.textures = {"wood", "missing"};
    ModelNode root;
    root.name = "root";
    m.nodes.push_back(root);
    ModelNode body;
    body.name = "body";
    body.parent = 0;
    body.primitive = Primitive::Box;
    body.size = {2.0f, 1.0f, 1.0f};
    body.position = {0.0f, 1.0f, 0.0f};
    body.slot = MaterialSlot::Primary;
    body.faceTexture[2] = {0, 1, {0.5f, 0.0f, 0.5f, 0.5f}};
    body.faceTexture[3] = {1, 0, {0, 0, 1, 1}}; // not in the atlas: plain colour
    m.nodes.push_back(body);
    ModelNode gem;
    gem.name = "gem";
    gem.parent = 1;
    gem.primitive = Primitive::Sphere;
    gem.segments = 10;
    gem.faceColor.fill(0x80FF00FFu);
    m.nodes.push_back(gem);

    ModelAtlas atlas;
    atlas.size = 64;
    atlas.rects["wood"] = {0.25f, 0.5f, 0.5f, 0.25f};
    std::vector<glm::mat4> mats;
    evaluate(m, nullptr, mats);
    auto slots = m.slotColors;
    slots[static_cast<size_t>(MaterialSlot::Primary)] = 0x112233FFu;
    ModelDrawList list;
    appendModel(list, m, mats, glm::translate(glm::mat4(1.0f), {10, 0, 0}), slots, &atlas);
    REQUIRE(list.draws.size() == 2); // the root has no primitive
    const auto& b = list.draws[0];
    CHECK(b.mesh == meshKey(Primitive::Box, 0));
    CHECK(b.inst.rows[0][0] == doctest::Approx(2.0f)); // x scale
    CHECK(b.inst.rows[0][3] == doctest::Approx(10.0f)); // world x
    CHECK(b.inst.rows[1][3] == doctest::Approx(1.0f));
    CHECK(b.inst.faceColor[0] == 0x112233FFu);
    CHECK(b.inst.texFlags == ((1u << 2) | (1u << (8 + 4))));
    REQUIRE(list.faceRects.size() == 6);
    CHECK(list.faceRects[2].x == doctest::Approx(0.25f + 0.5f * 0.5f));
    CHECK(list.faceRects[2].z == doctest::Approx(0.25f));
    CHECK(list.draws[1].mesh == meshKey(Primitive::Sphere, 10));
    CHECK(list.draws[1].inst.texFlags == 0);

    ModelDrawList tinted;
    appendModel(tinted, m, mats, glm::mat4(1.0f), slots, nullptr, 0x808080FFu);
    CHECK(tinted.draws[1].inst.faceColor[0] == 0x408000FFu);
    CHECK(tinted.faceRects.empty());
}

TEST_CASE("Model texture atlas scales 16/32/64 px images and PNGs round-trip")
{
    TileImage small{"a/small", 16, 16, std::vector<u8>(16 * 16 * 4, 0)};
    for (size_t i = 0; i < small.rgba.size(); i += 4) small.rgba[i] = static_cast<u8>(i / 4); // red = pixel index
    TileImage med{"med", 32, 32, std::vector<u8>(32 * 32 * 4, 200)};
    TileImage big{"blocks/stone", 64, 64, std::vector<u8>(64 * 64 * 4, 150)};
    TileImage odd{"odd", 20, 20, std::vector<u8>(20 * 20 * 4, 0)};
    std::string err;
    auto atlas = packModelTextures({big, med, small, odd}, 1024, &err);
    REQUIRE_MESSAGE(atlas, err);
    CHECK(atlas->rects.size() == 3);
    CHECK(atlas->warnings.size() == 1);
    const glm::vec4 r = atlas->rects.at("a/small");
    const i32 x0 = static_cast<i32>(r.x * static_cast<float>(atlas->size) + 0.5f), y0 = static_cast<i32>(r.y * static_cast<float>(atlas->size) + 0.5f);
    auto red = [&](i32 x, i32 y)
    { return atlas->rgba[static_cast<size_t>(((y0 + y) * atlas->size + x0 + x) * 4)]; };
    CHECK(red(0, 0) == 0);
    CHECK(red(3, 3) == 0);  // 4x scaled into 64x64 slot
    CHECK(red(4, 0) == 1);
    CHECK(red(0, 4) == 16);
    CHECK(red(-1, 0) == 0); // gutter repeats the edge
    CHECK(!packModelTextures({big}, 32, &err));

    const auto png = encodePng(16, 16, small.rgba);
    auto back = decodePng(png, "x", &err);
    REQUIRE_MESSAGE(back, err);
    CHECK(back->width == 16);
    CHECK(back->rgba == small.rgba);
}

TEST_CASE("buildModelAtlas includes block textures under blocks/ prefix")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    auto atlas = buildModelAtlas(assets.vfs, 4096, &err);
    REQUIRE_MESSAGE(atlas, err);
    CHECK(atlas->rects.contains("blocks/grass_top"));
    CHECK(atlas->rects.contains("blocks/stone_generic"));
}

TEST_CASE("Picking finds the nearest primitive under a ray; decompose inverts toMatrix")
{
    Model m;
    m.nodes.push_back({});
    m.nodes[0].name = "root";
    for (float z : {0.0f, -2.0f})
    {
        ModelNode n;
        n.name = z == 0.0f ? "near" : "far";
        n.parent = 0;
        n.primitive = Primitive::Box;
        n.position = {0.0f, 1.0f, z};
        m.nodes.push_back(n);
    }
    std::vector<glm::mat4> mats;
    evaluate(m, nullptr, mats);
    CHECK(pickPrimitive(m, mats, {0.0f, 1.0f, 5.0f}, {0, 0, -1}) == 1);  // from the front: "near" first
    CHECK(pickPrimitive(m, mats, {0.0f, 1.0f, -9.0f}, {0, 0, 1}) == 2);  // from behind: "far" first
    CHECK(pickPrimitive(m, mats, {3.0f, 1.0f, 5.0f}, {0, 0, -1}) == -1); // misses
    CHECK(rayUnitBox(glm::mat4(1.0f), {0, 0, 5}, {0, 0, -1}) == doctest::Approx(4.5f));

    const NodeTransform t{{1.0f, 2.0f, 3.0f}, glm::angleAxis(0.7f, glm::normalize(glm::vec3(1, 2, 0.5f))), {0.5f, 2.0f, 1.5f}};
    const NodeTransform d = decompose(toMatrix(t));
    CHECK(glm::length(d.position - t.position) < 1e-5f);
    CHECK(glm::length(d.scale - t.scale) < 1e-5f);
    CHECK(std::abs(glm::dot(d.rotation, t.rotation)) == doctest::Approx(1.0f).epsilon(1e-5));
}

TEST_CASE("Planes align front/back UVs, mirror textures onto the back, compute flat bounds and pick cleanly")
{
    // Every front (+Y) and back (-Y) vertex at the same 3D corner must carry identical UVs so
    // double-sided alpha-cutout silhouettes line up on both sides.
    const auto mesh = buildPrimitiveMesh(Primitive::Plane, 0);
    for (const auto& a : mesh.vertices)
    {
        if (a.face != 2) continue;
        bool matched = false;
        for (const auto& b : mesh.vertices)
        {
            if (b.face == 3 && glm::length(a.pos - b.pos) < 1e-5f)
            {
                CHECK(b.uv.x == doctest::Approx(a.uv.x));
                CHECK(b.uv.y == doctest::Approx(a.uv.y));
                matched = true;
            }
        }
        CHECK(matched);
    }

    // Double-sided auto-mirror: setting only Front (+Y) copies to Back (-Y); setting Back overrides it.
    Model m;
    m.textures = {"fur_front", "fur_back"};
    ModelNode root;
    root.name = "root";
    m.nodes.push_back(root);
    ModelNode hair;
    hair.name = "mane";
    hair.parent = 0;
    hair.primitive = Primitive::Plane;
    hair.position = {0.0f, 1.0f, 0.0f};
    hair.size = {0.6f, 0.0f, 0.4f};
    hair.faceTexture[2] = {0, 2, {0.0f, 0.0f, 1.0f, 1.0f}};
    m.nodes.push_back(hair);

    ModelNode ear;
    ear.name = "ear";
    ear.parent = 0;
    ear.primitive = Primitive::Plane;
    ear.position = {0.0f, 2.0f, 0.0f};
    ear.size = {0.2f, 0.5f, 0.2f}; // non-zero size.y still produces flat bounds
    ear.faceTexture[2] = {0, 0, {0, 0, 1, 1}};
    ear.faceTexture[3] = {1, 1, {0, 0, 1, 1}};
    m.nodes.push_back(ear);

    computeBounds(m);
    CHECK(m.boundsMin.y == doctest::Approx(1.0f));
    CHECK(m.boundsMax.y == doctest::Approx(2.0f));

    ModelAtlas atlas;
    atlas.size = 64;
    atlas.rects["fur_front"] = {0.0f, 0.0f, 0.5f, 0.5f};
    atlas.rects["fur_back"] = {0.5f, 0.0f, 0.5f, 0.5f};
    std::vector<glm::mat4> mats;
    evaluate(m, nullptr, mats);
    ModelDrawList list;
    appendModel(list, m, mats, glm::mat4(1.0f), m.slotColors, &atlas);
    REQUIRE(list.draws.size() == 2);
    // Hair plane: face 3 mirrored from face 2 (textured bit + rotation 2 + same UV rect).
    const auto& hd = list.draws[0];
    CHECK((hd.inst.texFlags & (1u << 2)) != 0u);
    CHECK((hd.inst.texFlags & (1u << 3)) != 0u);
    CHECK(((hd.inst.texFlags >> (8 + 2 * 3)) & 3u) == 2u);
    CHECK(list.faceRects[hd.inst.texBase + 3] == list.faceRects[hd.inst.texBase + 2]);
    // Ear plane: explicit face 3 texture kept distinct from face 2.
    const auto& ed = list.draws[1];
    CHECK(((ed.inst.texFlags >> (8 + 2 * 3)) & 3u) == 1u);
    CHECK(list.faceRects[ed.inst.texBase + 3].x == doctest::Approx(0.5f));

    // Picking a flat plane (size.y == 0) works from both sides and misses outside its quad.
    CHECK(pickPrimitive(m, mats, {0.1f, 3.0f, 0.1f}, {0, -1, 0}) == 2);  // hits ear at y=2 first
    CHECK(pickPrimitive(m, mats, {0.25f, 3.0f, 0.0f}, {0, -1, 0}) == 1); // misses ear (x in [-0.1,0.1]), hits mane
    CHECK(pickPrimitive(m, mats, {0.0f, 0.0f, 0.0f}, {0, 1, 0}) == 1);   // hits mane from below (-Y side)
    CHECK(pickPrimitive(m, mats, {0.5f, 3.0f, 0.0f}, {0, -1, 0}) == -1); // misses both
}

TEST_CASE("orderModelDraws separates opaque and sorts translucent back-to-front")
{
    auto makeDraw = [](u16 mesh, float z, u32 rgba)
    {
        ModelDraw d;
        d.mesh = mesh;
        d.inst.rows[0][0] = 1.0f;
        d.inst.rows[1][1] = 1.0f;
        d.inst.rows[2][2] = 1.0f;
        d.inst.rows[2][3] = z;
        for (u32& c : d.inst.faceColor) c = rgba;
        return d;
    };

    const u16 boxMesh = meshKey(Primitive::Box, 0);
    const u16 cylMesh = meshKey(Primitive::Cylinder, 12);

    std::vector<ModelDraw> draws = {
        makeDraw(cylMesh, 5.0f, 0xFFFFFFFFu),  // 0: opaque cyl
        makeDraw(boxMesh, 4.0f, 0x80C0E066u),  // 1: translucent box (near)
        makeDraw(boxMesh, 2.0f, 0xFFFFFFFFu),  // 2: opaque box
        makeDraw(boxMesh, 12.0f, 0x80C0E066u), // 3: translucent box (far)
        makeDraw(cylMesh, 8.0f, 0x80C0E066u),  // 4: translucent cyl (mid)
        makeDraw(boxMesh, 10.0f, 0x80C0E066u), // 5: translucent box (mid-far)
    };

    CHECK_FALSE(isTranslucentDraw(draws[0]));
    CHECK(isTranslucentDraw(draws[1]));

    const OrderedModelDraws ordered = orderModelDraws(draws, 64, glm::vec3(0.0f, 0.0f, 0.0f));
    REQUIRE(ordered.order.size() == 6);
    // Opaque first, grouped by mesh (Box < Cylinder).
    CHECK(ordered.order[0] == 2);
    CHECK(ordered.order[1] == 0);
    REQUIRE(ordered.opaqueGroups.size() == 2);
    CHECK(ordered.opaqueGroups[0].mesh == boxMesh);
    CHECK(ordered.opaqueGroups[0].first == 0);
    CHECK(ordered.opaqueGroups[0].count == 1);
    CHECK(ordered.opaqueGroups[1].mesh == cylMesh);
    CHECK(ordered.opaqueGroups[1].first == 1);
    CHECK(ordered.opaqueGroups[1].count == 1);

    // Translucent next, sorted strictly back-to-front: z=12 (3), z=10 (5), z=8 (4), z=4 (1).
    CHECK(ordered.order[2] == 3);
    CHECK(ordered.order[3] == 5);
    CHECK(ordered.order[4] == 4);
    CHECK(ordered.order[5] == 1);
    REQUIRE(ordered.translucentGroups.size() == 3);
    CHECK(ordered.translucentGroups[0].mesh == boxMesh);
    CHECK(ordered.translucentGroups[0].first == 2);
    CHECK(ordered.translucentGroups[0].count == 2); // 3 and 5 share consecutive boxMesh
    CHECK(ordered.translucentGroups[1].mesh == cylMesh);
    CHECK(ordered.translucentGroups[1].first == 4);
    CHECK(ordered.translucentGroups[1].count == 1);
    CHECK(ordered.translucentGroups[2].mesh == boxMesh);
    CHECK(ordered.translucentGroups[2].first == 5);
    CHECK(ordered.translucentGroups[2].count == 1);
}
