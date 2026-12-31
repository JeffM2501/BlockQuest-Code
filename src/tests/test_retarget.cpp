// glTF animation import (bq/model/Gltf, bq/model/Retarget): reading .glb and .gltf, bone name
// matching, and retargeting onto a model with fewer nodes than the skeleton.
#include <algorithm>
#include <doctest.h>
#include "bq/model/Retarget.h"

#include <glm/gtc/quaternion.hpp>
#include <nlohmann/json.hpp>

#include <cstring>

using namespace bq;
using namespace bq::model;
using nlohmann::json;

namespace
{

// A source rig facing +Z in T-pose: hips > spine > chest > UpperArm.L > LowerArm.L, the left arm
// along +X. One animation, "Rig|Wave": over 1 s the spine leans 20 degrees about Z and the upper
// arm turns -90 degrees about Z (down); the hips rise 0.1 m.
struct Builder
{
    std::vector<u8> bin;
    json j;
    size_t add(const std::vector<float>& f, const char* type)
    {
        const size_t off = bin.size();
        bin.resize(off + f.size() * 4);
        std::memcpy(bin.data() + off, f.data(), f.size() * 4);
        j["bufferViews"].push_back({{"buffer", 0}, {"byteOffset", off}, {"byteLength", f.size() * 4}});
        const size_t comps = std::string(type) == "SCALAR" ? 1 : std::string(type) == "VEC3" ? 3 : std::string(type) == "VEC4" ? 4 : 16;
        j["accessors"].push_back({{"bufferView", j["bufferViews"].size() - 1}, {"componentType", 5126}, {"count", f.size() / comps}, {"type", type}});
        return j["accessors"].size() - 1;
    }
};

json node(const char* name, glm::vec3 t, std::vector<int> children = {})
{
    json n = {{"name", name}, {"translation", {t.x, t.y, t.z}}};
    if (!children.empty()) n["children"] = children;
    return n;
}

std::vector<u8> sourceGlb(bool asGlb)
{
    Builder b;
    b.j["asset"] = {{"version", "2.0"}};
    // Listed children-first on purpose: the reader reorders parent-first.
    b.j["nodes"] = json::array({
        node("LowerArm.L", {0.3f, 0, 0}),             // 0
        node("UpperArm.L", {0.2f, 0, 0}, {0}),        // 1
        node("chest", {0, 0.2f, 0}, {1}),             // 2
        node("spine", {0, 0.2f, 0}, {2}),             // 3
        node("hips", {0, 1.0f, 0}, {3}),              // 4
        json{{"name", "Rig"}, {"children", {6, 4}}},  // 5
        json{{"name", "UpperArm.L"}, {"mesh", 0}},    // 6: a mesh named after the bone it rides on
    });
    b.j["scenes"] = {{{"nodes", {5}}}};
    const size_t times = b.add({0.0f, 1.0f}, "SCALAR");
    const glm::quat lean = glm::angleAxis(glm::radians(20.0f), glm::vec3(0, 0, 1));
    const glm::quat down = glm::angleAxis(glm::radians(-90.0f), glm::vec3(0, 0, 1));
    const size_t spineRot = b.add({0, 0, 0, 1, lean.x, lean.y, lean.z, lean.w}, "VEC4");
    const size_t armRot = b.add({0, 0, 0, 1, down.x, down.y, down.z, down.w}, "VEC4");
    const size_t hipsPos = b.add({0, 1.0f, 0, 0, 1.1f, 0}, "VEC3");
    b.j["animations"] = json::array({{{"name", "Rig|Wave"},
        {"samplers", {{{"input", times}, {"output", spineRot}}, {{"input", times}, {"output", armRot}}, {{"input", times}, {"output", hipsPos}}}},
        {"channels", {{{"sampler", 0}, {"target", {{"node", 3}, {"path", "rotation"}}}}, {{"sampler", 1}, {"target", {{"node", 1}, {"path", "rotation"}}}},
                         {{"sampler", 2}, {"target", {{"node", 4}, {"path", "translation"}}}}}}}});
    // A skin over the arm with identity-rotation bind matrices at the T-pose.
    std::vector<float> ibm;
    for (glm::vec3 p : {glm::vec3(0.2f, 1.4f, 0), glm::vec3(0.5f, 1.4f, 0)})
    {
        const glm::mat4 m = glm::inverse(glm::translate(glm::mat4(1.0f), p));
        ibm.insert(ibm.end(), &m[0][0], &m[0][0] + 16);
    }
    b.j["skins"] = {{{"joints", {1, 0}}, {"inverseBindMatrices", b.add(ibm, "MAT4")}}};
    while (b.bin.size() % 4) b.bin.push_back(0);

    if (!asGlb)
    {
        static const char* k = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string s;
        for (size_t i = 0; i < b.bin.size(); i += 3)
        {
            const u32 v = (b.bin[i] << 16) | ((i + 1 < b.bin.size() ? b.bin[i + 1] : 0) << 8) | (i + 2 < b.bin.size() ? b.bin[i + 2] : 0);
            s += k[(v >> 18) & 63];
            s += k[(v >> 12) & 63];
            s += i + 1 < b.bin.size() ? k[(v >> 6) & 63] : '=';
            s += i + 2 < b.bin.size() ? k[v & 63] : '=';
        }
        b.j["buffers"] = {{{"byteLength", b.bin.size()}, {"uri", "data:application/octet-stream;base64," + s}}};
        const std::string text = b.j.dump();
        return {text.begin(), text.end()};
    }
    b.j["buffers"] = {{{"byteLength", b.bin.size()}}};
    std::string text = b.j.dump();
    while (text.size() % 4) text += ' ';
    std::vector<u8> out;
    auto u32le = [&](u32 v) { for (int i = 0; i < 4; ++i) out.push_back(static_cast<u8>(v >> (8 * i))); };
    u32le(0x46546C67);
    u32le(2);
    u32le(static_cast<u32>(12 + 8 + text.size() + 8 + b.bin.size()));
    u32le(static_cast<u32>(text.size()));
    u32le(0x4E4F534A);
    out.insert(out.end(), text.begin(), text.end());
    u32le(static_cast<u32>(b.bin.size()));
    u32le(0x004E4942);
    out.insert(out.end(), b.bin.begin(), b.bin.end());
    return out;
}

// Our side: the arm hangs down and there is one torso where the source has spine and chest.
Model targetModel()
{
    Model m;
    auto add = [&](const char* name, i32 parent, glm::vec3 p)
    {
        ModelNode n;
        n.name = name;
        n.parent = parent;
        n.position = p;
        m.nodes.push_back(n);
    };
    add("root", -1, {0, 0, 0});
    add("hips", 0, {0, 0.88f, 0});
    add("torso", 1, {0, 0.25f, 0});
    add("upper_arm_l", 2, {-0.2f, 0.3f, 0});
    add("lower_arm_l", 3, {0, -0.3f, 0});
    add("hand_l", 4, {0, -0.25f, 0});
    return m;
}

std::vector<glm::mat4> worldAt(const Clip& c, const Model& m, float t)
{
    Pose p;
    samplePose(c, bindClip(c, m), m, t, p);
    std::vector<glm::mat4> w;
    evaluate(m, &p, w);
    return w;
}

glm::vec3 dirOf(const std::vector<glm::mat4>& w, size_t a, size_t b) { return glm::normalize(glm::vec3(w[b][3]) - glm::vec3(w[a][3])); }

} // namespace

TEST_CASE("glTF: a .glb and a .gltf with an embedded buffer read the same skeleton and animation")
{
    for (bool glb : {true, false})
    {
        const auto bytes = sourceGlb(glb);
        auto r = readGltf(bytes);
        REQUIRE_MESSAGE(r.asset, r.error);
        const GltfAsset& a = *r.asset;
        REQUIRE(a.bones.size() == 7);
        for (size_t i = 0; i < a.bones.size(); ++i) CHECK(a.bones[i].parent < static_cast<i32>(i)); // parent-first
        CHECK(a.bones[0].name == "Rig");
        const i32 arm = a.findBone("UpperArm.L");
        REQUIRE(arm >= 0);
        CHECK(a.bones[static_cast<size_t>(arm)].joint);
        CHECK(a.bones[static_cast<size_t>(arm)].hasBind);
        // The joint keeps the name; the mesh that shares it is renamed and isn't a bone.
        const i32 mesh = a.findBone("UpperArm.L (mesh)");
        REQUIRE(mesh >= 0);
        CHECK(!a.isBone(static_cast<size_t>(mesh)));
        CHECK(a.isBone(static_cast<size_t>(arm)));
        CHECK(glm::vec3(a.bones[static_cast<size_t>(arm)].bindGlobal[3]).x == doctest::Approx(0.2f));
        REQUIRE(a.animations.size() == 1);
        CHECK(a.animations[0].length == doctest::Approx(1.0f));
        CHECK(a.animations[0].channels.size() == 3);
        // Halfway, the hips have risen half of 0.1 m.
        std::vector<NodeTransform> l;
        a.sample(a.animations[0], 0.5f, l);
        CHECK(l[static_cast<size_t>(a.findBone("hips"))].position.y == doctest::Approx(1.05f));
    }
    CHECK(!readGltf(std::vector<u8>{1, 2, 3}).asset);
}

TEST_CASE("Retarget: bone names map onto the standard humanoid nodes")
{
    CHECK(standardNodeFor("mixamorig:LeftForeArm") == "lower_arm_l");
    CHECK(standardNodeFor("mixamorig:RightUpLeg") == "upper_leg_r");
    CHECK(standardNodeFor("UpperArm.R") == "upper_arm_r");
    CHECK(standardNodeFor("hip_L") == "upper_leg_l");
    CHECK(standardNodeFor("Hips") == "hips");
    CHECK(standardNodeFor("thigh_l") == "upper_leg_l");
    CHECK(standardNodeFor("Spine2") == "torso");
    CHECK(standardNodeFor("Foot.L") == "foot_l");
    CHECK(standardNodeFor("Index2.L").empty());

    auto r = readGltf(sourceGlb(true));
    REQUIRE(r.asset);
    const Model m = targetModel();
    const auto map = autoMapBones(*r.asset, m);
    auto bone = [&](const char* n) { const i32 b = map[static_cast<size_t>(m.findNode(n))]; return b < 0 ? std::string() : r.asset->bones[static_cast<size_t>(b)].name; };
    CHECK(bone("root").empty()); // no bone of that name and not a slot
    CHECK(bone("hips") == "hips");
    CHECK(bone("torso") == "chest"); // the higher of spine and chest
    CHECK(bone("upper_arm_l") == "UpperArm.L");
    CHECK(bone("lower_arm_l") == "LowerArm.L");
    CHECK(bone("hand_l").empty());
}

TEST_CASE("Retarget: skipped bones fold into the mapped ones, limbs follow their bones' directions")
{
    auto r = readGltf(sourceGlb(true));
    REQUIRE(r.asset);
    const GltfAsset& src = *r.asset;
    const Model m = targetModel();
    RetargetSettings s;
    s.map = autoMapBones(src, m);
    std::vector<std::string> notes;
    const Clip c = retargetAnimation(src, src.animations[0], m, s, &notes);
    CHECK(validate(c).empty());
    CHECK(c.length == doctest::Approx(1.0f));

    const size_t hips = 1, torso = 2, upper = 3, lower = 4, hand = 5;
    // The torso takes the chest's world turn, which is the spine's lean (the source faces +Z, so
    // a lean about +Z becomes one about -Z for a model facing -Z).
    const auto w1 = worldAt(c, m, 1.0f);
    const glm::quat torsoRot = glm::normalize(decompose(w1[torso]).rotation);
    const glm::quat want = glm::angleAxis(glm::radians(-20.0f), glm::vec3(0, 0, 1));
    CHECK(std::abs(glm::dot(torsoRot, want)) == doctest::Approx(1.0f).epsilon(1e-4));

    // At the start the arm is out to the side like the source's T-pose (left is -X for us); at
    // the end it hangs, with the spine's lean on top.
    const auto w0 = worldAt(c, m, 0.0f);
    CHECK(dirOf(w0, upper, lower).x == doctest::Approx(-1.0f).epsilon(1e-3));
    const glm::vec3 d1 = dirOf(w1, upper, lower);
    const glm::vec3 expect = want * glm::vec3(0, -1, 0);
    CHECK(glm::dot(d1, expect) == doctest::Approx(1.0f).epsilon(1e-3));
    // The unmapped hand stays straight on its forearm.
    CHECK(glm::dot(dirOf(w1, lower, hand), d1) == doctest::Approx(1.0f).epsilon(1e-3));

    // The hips rise 0.1 m, scaled by the heights (0.88 / 1.0); in place keeps X and Z.
    const float rise = glm::vec3(w1[hips][3]).y - 0.88f;
    CHECK(rise == doctest::Approx(0.088f).epsilon(1e-3));

    // Without alignment the arm keeps its rest pose at the start and turns with the source.
    s.alignBones = false;
    const Clip plain = retargetAnimation(src, src.animations[0], m, s);
    CHECK(dirOf(worldAt(plain, m, 0.0f), upper, lower).y == doctest::Approx(-1.0f).epsilon(1e-3));

    // Straight blends need only the end keys.
    for (const auto& t : c.tracks) CHECK(t.keys.size() <= 2);
}

TEST_CASE("Retarget: progress reports climb, and returning false stops the work")
{
    auto r = readGltf(sourceGlb(true));
    REQUIRE(r.asset);
    const GltfAsset& src = *r.asset;
    const Model m = targetModel();
    RetargetSettings s;
    s.map = autoMapBones(src, m);
    s.fps = 120.0f; // enough frames for several reports
    std::vector<float> seen;
    const Clip full = retargetAnimation(src, src.animations[0], m, s, nullptr, [&](float f)
    {
        seen.push_back(f);
        return true;
    });
    CHECK(!full.tracks.empty());
    REQUIRE(seen.size() >= 2);
    CHECK(std::is_sorted(seen.begin(), seen.end()));
    CHECK(seen.front() >= 0.0f);
    CHECK(seen.back() < 1.0f);
    // The same clip with or without a callback.
    const Clip plain = retargetAnimation(src, src.animations[0], m, s);
    REQUIRE(plain.tracks.size() == full.tracks.size());
    for (size_t t = 0; t < plain.tracks.size(); ++t) CHECK(plain.tracks[t].keys.size() == full.tracks[t].keys.size());

    int calls = 0;
    const Clip stopped = retargetAnimation(src, src.animations[0], m, s, nullptr, [&](float) { return ++calls < 2; });
    CHECK(stopped.tracks.empty());
    CHECK(calls == 2);
}

TEST_CASE("Retarget: clip names, looping and settings round trip")
{
    GltfAsset a;
    for (const char* n : {"Robot_Idle", "Robot_Walking", "Robot_Death"}) a.animations.push_back({n, 0.0f, 1.0f, {}});
    CHECK(clipNameFor(a, 0) == "idle");
    CHECK(clipNameFor(a, 1) == "walking");
    GltfAsset b;
    for (const char* n : {"Armature|Run", "1_idle"}) b.animations.push_back({n, 0.0f, 1.0f, {}});
    CHECK(clipNameFor(b, 0) == "run");
    CHECK(clipNameFor(b, 1) == "idle");

    Clip idle;
    idle.name = "idle";
    CHECK(looksLooping(idle));
    Clip death;
    death.name = "death";
    death.tracks.push_back({"torso", Channel::Rotation, {{0.0f, glm::vec4(0, 0, 0, 1)}, {1.0f, glm::vec4(0.7071f, 0, 0, 0.7071f)}}});
    CHECK(!looksLooping(death));

    auto r = readGltf(sourceGlb(true));
    REQUIRE(r.asset);
    const Model m = targetModel();
    RetargetSettings s;
    s.map = autoMapBones(*r.asset, m);
    s.offset.assign(m.nodes.size(), glm::vec3(0.0f));
    s.offset[3] = {10.0f, 0.0f, -5.0f};
    s.reference = RetargetReference::Rest;
    s.sourceFacing = 2;
    s.inPlace = false;
    s.rootNode = 1;
    s.fps = 24.0f;
    RetargetSettings back;
    REQUIRE(parseRetargetSettings(retargetSettingsJson(s, *r.asset, m), *r.asset, m, back));
    CHECK(back.map == s.map);
    CHECK(back.offset == s.offset);
    CHECK(back.reference == s.reference);
    CHECK(back.sourceFacing == 2);
    CHECK(!back.inPlace);
    CHECK(back.rootNode == 1);
    CHECK(back.fps == 24.0f);
}

TEST_CASE("Retarget: the hips move although a root bone on the ground is mapped too")
{
    auto r = readGltf(sourceGlb(true));
    REQUIRE(r.asset);
    const Model m = targetModel();
    RetargetSettings s;
    s.map = autoMapBones(*r.asset, m);
    s.map[0] = r.asset->findBone("Rig"); // stays put; the hips above it rise by a tenth of their height
    REQUIRE(s.map[0] >= 0);
    s.offset.assign(m.nodes.size(), glm::vec3(0.0f));
    for (const float tilt : {0.0f, 20.0f}) // a root turned over its feet doesn't swing the hips away
    {
        CAPTURE(tilt);
        s.offset[0] = {tilt, 0.0f, 0.0f};
        const Clip c = retargetAnimation(*r.asset, r.asset->animations[0], m, s);
        for (const auto& t : c.tracks)
            if (t.channel == Channel::Position) CHECK(t.node == "hips");
        for (const float t : {0.0f, 0.5f, 1.0f})
        {
            const glm::vec3 hips(worldAt(c, m, t)[1][3]);
            CHECK(std::abs(hips.x) < 0.005f);
            CHECK(hips.y == doctest::Approx(0.88f * (1.0f + 0.1f * t)).epsilon(0.005));
            CHECK(std::abs(hips.z) < 0.005f);
        }
    }
}
