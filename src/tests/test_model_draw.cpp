#include <doctest.h>

#include "bq/model/ModelDraw.h"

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
    CHECK(buildPrimitiveMesh(Primitive::None, 0).indices.empty());

    CHECK(meshKey(Primitive::Box, 12) == meshKey(Primitive::Box, 30));
    CHECK(meshKey(Primitive::Cylinder, 12) != meshKey(Primitive::Cylinder, 16));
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

TEST_CASE("Model texture atlas doubles 16 px images and PNGs round-trip")
{
    TileImage small{"a/small", 16, 16, std::vector<u8>(16 * 16 * 4, 0)};
    for (size_t i = 0; i < small.rgba.size(); i += 4) small.rgba[i] = static_cast<u8>(i / 4); // red = pixel index
    TileImage big{"big", 32, 32, std::vector<u8>(32 * 32 * 4, 200)};
    TileImage odd{"odd", 20, 20, std::vector<u8>(20 * 20 * 4, 0)};
    std::string err;
    auto atlas = packModelTextures({big, small, odd}, 1024, &err);
    REQUIRE_MESSAGE(atlas, err);
    CHECK(atlas->rects.size() == 2);
    CHECK(atlas->warnings.size() == 1);
    const glm::vec4 r = atlas->rects.at("a/small");
    const i32 x0 = static_cast<i32>(r.x * static_cast<float>(atlas->size) + 0.5f), y0 = static_cast<i32>(r.y * static_cast<float>(atlas->size) + 0.5f);
    auto red = [&](i32 x, i32 y)
    { return atlas->rgba[static_cast<size_t>(((y0 + y) * atlas->size + x0 + x) * 4)]; };
    CHECK(red(0, 0) == 0);
    CHECK(red(1, 1) == 0);  // doubled
    CHECK(red(2, 0) == 1);
    CHECK(red(0, 2) == 16);
    CHECK(red(-1, 0) == 0); // gutter repeats the edge
    CHECK(!packModelTextures({big}, 32, &err));

    const auto png = encodePng(16, 16, small.rgba);
    auto back = decodePng(png, "x", &err);
    REQUIRE_MESSAGE(back, err);
    CHECK(back->width == 16);
    CHECK(back->rgba == small.rgba);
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
