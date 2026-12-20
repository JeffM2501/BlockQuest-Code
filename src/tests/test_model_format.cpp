#include <doctest.h>

#include "bq/core/CommandLine.h"
#include "bq/model/Animation.h"
#include "bq/model/Model.h"
#include "bq/vfs/AssetSystem.h"

#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>

#include <cmath>
#include <optional>

using namespace bq;
using namespace bq::model;

namespace
{

Model makeArm()
{
    Model m;
    m.textures = {"wood/plank"};
    ModelNode root;
    root.name = "root";
    m.nodes.push_back(root);
    ModelNode shoulder;
    shoulder.name = "upper_arm_r";
    shoulder.parent = 0;
    shoulder.position = {0.4f, 1.4f, 0.0f};
    shoulder.rotation = glm::angleAxis(glm::radians(90.0f), glm::vec3(0, 0, 1));
    shoulder.primitive = Primitive::Box;
    shoulder.size = {0.2f, 0.6f, 0.2f};
    shoulder.offset = {0.0f, -0.3f, 0.0f};
    shoulder.slot = MaterialSlot::Skin;
    m.nodes.push_back(shoulder);
    ModelNode hand;
    hand.name = "hand_r";
    hand.parent = 1;
    hand.position = {0.0f, -0.6f, 0.0f};
    hand.scale = {2.0f, 2.0f, 2.0f};
    hand.primitive = Primitive::Cylinder;
    hand.segments = 8;
    hand.size = {0.1f, 0.1f, 0.1f};
    hand.faceColor = {0xFF0000FFu, 0x00FF00FFu, 0x0000FFFFu, 0xFFFFFFFFu, 0x000000FFu, 0x808080FFu};
    hand.faceTexture[2] = {0, 1, {0.0f, 0.0f, 0.5f, 0.5f}};
    m.nodes.push_back(hand);
    m.sockets.push_back({"hand_r", 2, {0.0f, -0.05f, 0.0f}, glm::quat(1, 0, 0, 0)});
    m.sets.push_back({"upper_body", {1, 2}});
    computeBounds(m);
    return m;
}

bool near(const glm::vec3& a, const glm::vec3& b, float eps = 1e-4f) { return glm::length(a - b) < eps; }

} // namespace

TEST_CASE("Model files round-trip byte for byte")
{
    const Model m = makeArm();
    CHECK(validate(m).empty());
    const auto bytes = writeModel(m);
    auto r = readModel(bytes);
    REQUIRE_MESSAGE(r.model, r.error);
    CHECK(*r.model == m);
    CHECK(writeModel(*r.model) == bytes);
    CHECK(r.model->findNode("hand_r") == 2);
    CHECK(r.model->findSocket("hand_r")->node == 2);
    CHECK(r.model->findSet("upper_body")->nodes.size() == 2);
    CHECK(r.model->findNode("nope") == -1);
}

TEST_CASE("Model reader refuses bad files with a reason")
{
    const auto good = writeModel(makeArm());
    auto refuse = [](std::vector<u8> bytes)
    { return readModel(bytes).error; };

    CHECK(refuse({'N', 'O', 'P', 'E'}).find("BQMD") != std::string::npos);
    auto newer = good;
    newer[4] = 99; // version
    CHECK(refuse(newer).find("version") != std::string::npos);
    CHECK(refuse(std::vector<u8>(good.begin(), good.end() - 3)).find("truncated") != std::string::npos);
    auto trailing = good;
    trailing.push_back(0);
    CHECK(refuse(trailing).find("trailing") != std::string::npos);

    // Rule violations, written by a well-formed writer.
    Model m = makeArm();
    m.nodes[1].parent = 2;
    CHECK(readModel(writeModel(m)).error.find("parent-first") != std::string::npos);
    m = makeArm();
    m.nodes[2].name = "upper_arm_r";
    CHECK(readModel(writeModel(m)).error.find("duplicate") != std::string::npos);
    m = makeArm();
    m.nodes[2].primitive = static_cast<Primitive>(kPrimitiveCount);
    CHECK(readModel(writeModel(m)).error.find("primitive") != std::string::npos);
    m = makeArm();
    m.nodes[1].rotation = glm::quat(2, 0, 0, 0);
    CHECK(readModel(writeModel(m)).error.find("unit quaternion") != std::string::npos);
    m = makeArm();
    m.nodes[2].faceTexture[0].texture = 5;
    CHECK(readModel(writeModel(m)).error.find("texture") != std::string::npos);
    m = makeArm();
    m.sockets[0].node = 7;
    CHECK(readModel(writeModel(m)).error.find("socket") != std::string::npos);
    m = makeArm();
    m.sets[0].nodes.push_back(40);
    CHECK(readModel(writeModel(m)).error.find("node set") != std::string::npos);
    m = makeArm();
    m.nodes[2].segments = 2;
    CHECK(readModel(writeModel(m)).error.find("segments") != std::string::npos);
}

TEST_CASE("Model evaluation: pivots, inherited transforms and scale")
{
    const Model m = makeArm();
    std::vector<glm::mat4> mats;
    evaluate(m, nullptr, mats);
    REQUIRE(mats.size() == 3);
    // The shoulder pivot sits at (0.4, 1.4, 0), rotated 90 degrees about z.
    CHECK(near(glm::vec3(mats[1][3]), {0.4f, 1.4f, 0.0f}));
    // The hand is 0.6 down the arm's local y, which the rotation turns to +x.
    CHECK(near(glm::vec3(mats[2][3]), {1.0f, 1.4f, 0.0f}));
    // The arm's box centre is 0.3 along the arm.
    const glm::mat4 box = primitiveMatrix(m.nodes[1], mats[1]);
    CHECK(near(glm::vec3(box[3]), {0.7f, 1.4f, 0.0f}));
    // The hand's x2 scale doubles its primitive (0.1 -> 0.2) and the socket offset.
    const glm::mat4 hand = primitiveMatrix(m.nodes[2], mats[2]);
    CHECK(glm::length(glm::vec3(hand[0])) == doctest::Approx(0.2f));
    const glm::mat4 sock = socketMatrix(m.sockets[0], mats);
    CHECK(near(glm::vec3(sock[3]), {1.1f, 1.4f, 0.0f}));
    // A pose replaces the rest transforms.
    Pose pose = restPose(m);
    pose[1].rotation = glm::quat(1, 0, 0, 0);
    evaluate(m, &pose, mats);
    CHECK(near(glm::vec3(mats[2][3]), {0.4f, 0.8f, 0.0f}));
}

TEST_CASE("Model bounds cover every primitive in the rest pose")
{
    const Model m = makeArm();
    CHECK(m.boundsMin.x == doctest::Approx(0.4f));
    CHECK(m.boundsMax.x == doctest::Approx(1.1f));
    CHECK(m.boundsMax.y == doctest::Approx(1.5f));
    CHECK(m.boundsMin.y == doctest::Approx(1.3f));
}

TEST_CASE("Model and clip dumps are readable JSON")
{
    bool ok = false;
    const auto text = dumpAssetJson(writeModel(makeArm()), &ok);
    CHECK(ok);
    CHECK(text.find("\"upper_arm_r\"") != std::string::npos);
    CHECK(text.find("\"cylinder\"") != std::string::npos);
    CHECK(text.find("\"hand_r\"") != std::string::npos);
    CHECK(dumpAssetJson(std::vector<u8>{1, 2, 3}, &ok).starts_with("error"));
    CHECK(!ok);
    CHECK(primitiveFromName("wedge") == Primitive::Wedge);
    CHECK(primitiveFromName("tri_pyramid") == Primitive::TriPyramid);
    CHECK(primitiveFromName("pyramid") == Primitive::Pyramid);
    CHECK(primitiveFromName("half_cylinder") == Primitive::HalfCylinder);
    CHECK(primitiveFromName("cone") == Primitive::Cone);
    CHECK(primitiveFromName("ring_4") == Primitive::Ring4);
    CHECK(primitiveFromName("ring_6") == Primitive::Ring6);
    CHECK(primitiveFromName("ring_8") == Primitive::Ring8);
    CHECK(slotFromName("material") == MaterialSlot::Material);
    CHECK(!primitiveFromName("blob"));
}

TEST_CASE("Model JSON imports back to the same model, with defaults and clear errors")
{
    const Model arm = makeArm();
    auto back = parseModelJson(dumpModelJson(arm));
    REQUIRE_MESSAGE(back.model, back.error);
    CHECK(*back.model == arm);
    CHECK(writeModel(*back.model) == writeModel(arm));

    // Hand-written form: defaults, euler degrees, short colours, textures named on faces.
    const char* text = R"({
      "slot_colors": {"primary": "#102030"},
      "nodes": [
        {"name": "root"},
        {"name": "body", "parent": "root", "primitive": "box", "size": [1, 2, 1], "euler": [0, 90, 0], "color": "#FF8000",
         "face_textures": [null, null, {"texture": "cloth", "rotation": 1}, null, null, null]},
        {"name": "ear", "parent": "body", "primitive": "tri_pyramid", "radius": 0.15, "height": 0.4},
        {"name": "tooth", "parent": "body", "primitive": "pyramid", "size": [0.06, 0.12, 0.08]},
        {"name": "arch", "parent": "body", "primitive": "half_cylinder", "size": [0.4, 0.2, 0.4], "segments": 10},
        {"name": "hat", "parent": "body", "primitive": "cone", "radius": 0.2, "height": 0.5, "segments": 16},
        {"name": "collar", "parent": "body", "primitive": "ring_4", "radius": 0.4, "inner_radius": 0.2, "height": 0.1},
        {"name": "nut", "parent": "body", "primitive": "ring_6", "radius": 0.3, "inner_ratio": 0.4, "height": 0.1},
        {"name": "wheel", "parent": "body", "primitive": "ring_8", "radius": 0.5, "inner_radius": 0.35, "height": 0.15}
      ],
      "sockets": [{"name": "chest", "node": "body", "position": [0, 0.5, 0]}],
      "sets": {"upper_body": ["body"]}
    })";
    auto hand = parseModelJson(text);
    REQUIRE_MESSAGE(hand.model, hand.error);
    const Model& m = *hand.model;
    CHECK(m.slotColors[static_cast<size_t>(MaterialSlot::Primary)] == 0x102030FFu);
    REQUIRE(m.nodes.size() == 9);
    CHECK(m.nodes[1].parent == 0);
    CHECK(m.nodes[1].faceColor[3] == 0xFF8000FFu);
    CHECK(near(m.nodes[1].rotation * glm::vec3(1, 0, 0), {0, 0, -1}));
    CHECK(m.nodes[2].primitive == Primitive::TriPyramid);
    CHECK(m.nodes[2].size == glm::vec3(0.3f, 0.4f, 0.3f));
    CHECK(m.nodes[3].primitive == Primitive::Pyramid);
    CHECK(m.nodes[3].size == glm::vec3(0.06f, 0.12f, 0.08f));
    CHECK(m.nodes[4].primitive == Primitive::HalfCylinder);
    CHECK(m.nodes[4].size == glm::vec3(0.4f, 0.2f, 0.4f));
    CHECK(m.nodes[4].segments == 10);
    CHECK(m.nodes[5].primitive == Primitive::Cone);
    CHECK(m.nodes[5].size == glm::vec3(0.4f, 0.5f, 0.4f));
    CHECK(m.nodes[5].segments == 16);
    CHECK(m.nodes[6].primitive == Primitive::Ring4);
    CHECK(m.nodes[6].segments == 50);
    CHECK(m.nodes[7].primitive == Primitive::Ring6);
    CHECK(m.nodes[7].segments == 40);
    CHECK(m.nodes[8].primitive == Primitive::Ring8);
    CHECK(m.nodes[8].segments == 70);
    CHECK(m.textures == std::vector<std::string>{"cloth"});
    CHECK(m.nodes[1].faceTexture[2].rotation == 1);
    CHECK(m.findSocket("chest"));
    CHECK(m.boundsMax.y == doctest::Approx(1.0f));
    CHECK(readModel(writeModel(m)).model);

    CHECK(parseModelJson("[1]").error == "not a JSON object");
    CHECK(parseModelJson(R"({"nodes": []})").error == "no nodes");
    CHECK(parseModelJson(R"({"nodes": [{"name": "a", "parent": "b"}, {"name": "b"}]})").error.find("must come earlier") != std::string::npos);
    CHECK(parseModelJson(R"({"nodes": [{"name": "a", "primitive": "blob"}]})").error.find("unknown primitive") != std::string::npos);
    CHECK(parseModelJson(R"({"nodes": [{"name": "a", "color": "red"}]})").error.find("colour") != std::string::npos);
    CHECK(parseModelJson(R"({"nodes": [{"name": "a"}], "sockets": [{"name": "s", "node": "zz"}]})").error.find("unknown node") != std::string::npos);
}

TEST_CASE("Real assets: every shipped model and clip loads, and clips bind to their model")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}, nullptr, vfs::AssetMode::Loose));
    for (const auto& path : assets.vfs.list("assets:/models"))
    {
        if (!path.ends_with(".bqmodel")) continue;
        auto bytes = assets.vfs.read(path);
        REQUIRE(bytes);
        auto r = readModel(*bytes);
        CHECK_MESSAGE(r.model, (path + ": " + r.error));
    }
    for (const auto& path : assets.vfs.list("assets:/animations"))
    {
        if (!path.ends_with(".bqanim")) continue;
        auto bytes = assets.vfs.read(path);
        REQUIRE(bytes);
        auto r = readClip(*bytes);
        REQUIRE_MESSAGE(r.clip, (path + ": " + r.error));
        // assets/animations/<model>/<clip>.bqanim binds to assets/models/<model>.bqmodel.
        const auto dir = path.substr(0, path.rfind('/'));
        const auto modelId = dir.substr(dir.rfind('/') + 1);
        if (auto mb = assets.vfs.read("assets:/models/" + modelId + ".bqmodel"))
            if (auto mr = readModel(*mb); mr.model)
            {
                const auto binding = bindClip(*r.clip, *mr.model);
                CHECK_MESSAGE(binding.missing.empty(), (path + " has tracks for nodes " + modelId + " lacks"));
            }
    }
}

TEST_CASE("Real assets: every creature and gear part has a starter model; humanoids share the skeleton")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}, nullptr, vfs::AssetMode::Loose));
    auto load = [&](const std::string& path) -> std::optional<Model>
    {
        auto bytes = assets.vfs.read(path);
        if (!bytes) return std::nullopt;
        return readModel(*bytes).model;
    };
    auto json = [&](const char* path)
    {
        auto bytes = assets.vfs.read(path);
        REQUIRE(bytes);
        return nlohmann::json::parse(bytes->begin(), bytes->end());
    };
    const auto creatures = json("assets:/data/creatures/creatures.json"); // keep the parsed file alive for the loop
    for (const auto& c : creatures["creatures"])
    {
        const std::string id = c["id"].get<std::string>();
        const std::string modelId = c.value("model", id);
        CHECK_MESSAGE(load("assets:/models/" + modelId + ".bqmodel"), id << " -> " << modelId);
    }
    const auto parts = json("assets:/data/items/parts.json");
    for (const auto& p : parts["parts"])
        if (p.contains("visuals") && !p["visuals"].empty())
        {
            const std::string id = p["id"].get<std::string>();
            CHECK_MESSAGE(load("assets:/models/parts/" + id + ".bqmodel"), id);
        }
    const char* kNodes[] = {"root", "hips", "torso", "head", "upper_arm_l", "upper_arm_r", "lower_arm_l", "lower_arm_r", "hand_l", "hand_r",
        "upper_leg_l", "upper_leg_r", "lower_leg_l", "lower_leg_r", "foot_l", "foot_r"};
    const char* kSockets[] = {"hand_r", "hand_l", "head", "neck", "chest", "back", "legs", "feet", "finger"};
    for (const char* id : {"humanoid", "humanoid_female", "ork", "ork_female", "skeleton"})
    {
        INFO(id);
        auto m = load(std::string("assets:/models/") + id + ".bqmodel");
        REQUIRE(m);
        for (const char* n : kNodes) CHECK_MESSAGE(m->findNode(n) >= 0, n);
        for (const char* s : kSockets) CHECK_MESSAGE(m->findSocket(s), s);
        for (const char* s : {"upper_body", "lower_body", "first_person"}) CHECK_MESSAGE(m->findSet(s), s);
    }
    // The player's sockets sit where the game's attach points put gear today.
    auto player = load("assets:/models/humanoid.bqmodel");
    auto playerF = load("assets:/models/humanoid_female.bqmodel");
    REQUIRE(player);
    REQUIRE(playerF);
    std::vector<glm::mat4> mats, matsF;
    evaluate(*player, nullptr, mats);
    evaluate(*playerF, nullptr, matsF);
    CHECK(near(glm::vec3(socketMatrix(*player->findSocket("head"), mats)[3]), {0.0f, 1.62f, 0.0f}, 0.02f));
    CHECK(near(glm::vec3(socketMatrix(*player->findSocket("hand_r"), mats)[3]), {0.38f, 0.72f, -0.14f}, 0.02f));
    CHECK(near(glm::vec3(socketMatrix(*player->findSocket("feet"), mats)[3]), {0.0f, 0.08f, 0.0f}, 0.02f));
    CHECK(player->boundsMax.y == doctest::Approx(1.8f).epsilon(0.02));

    // Every 3D hair, accessory, prop and outfit wearable referenced in layers.json loads and binds
    // cleanly onto both base humanoid bodies (either bone-bound or via a valid socket).
    const auto layers = json("assets:/data/appearance/layers.json");
    if (layers.contains("species") && layers["species"].contains("humanoid"))
    {
        const auto& hsp = layers["species"]["humanoid"];
        for (const char* cat : {"hair", "facial_hair", "accessory", "headgear", "top", "hands", "waist", "legs", "feet", "back", "main_hand", "off_hand"})
        {
            if (!hsp.contains(cat) || !hsp[cat].is_array()) continue;
            for (const auto& entry : hsp[cat])
            {
                const std::string sock = entry.value("socket", std::string());
                std::vector<std::string> mids;
                if (const std::string m = entry.value("model", std::string()); !m.empty()) mids.push_back(m);
                if (auto mit = entry.find("models"); mit != entry.end() && mit->is_object())
                    for (auto& [mk, mv] : mit->items())
                        if (mv.is_string() && !mv.get_ref<const std::string&>().empty()) mids.push_back(mv.get<std::string>());
                for (const std::string& mid : mids)
                {
                    INFO(cat << ":" << entry.value("id", std::string()) << " -> " << mid);
                    auto wm = load("assets:/models/" + mid + ".bqmodel");
                    REQUIRE(wm);
                    std::vector<glm::mat4> bm;
                    const bool boundM = evaluateBound(*wm, *player, mats, bm);
                    const bool boundF = evaluateBound(*wm, *playerF, matsF, bm);
                    CHECK(boundM == boundF);
                    if (!boundM)
                    {
                        CHECK_FALSE(sock.empty());
                        CHECK(player->findSocket(sock) != nullptr);
                        CHECK(playerF->findSocket(sock) != nullptr);
                    }
                }
            }
        }
    }
    if (layers.contains("species") && layers["species"].contains("skeleton"))
    {
        auto skel = load("assets:/models/skeleton.bqmodel");
        REQUIRE(skel);
        std::vector<glm::mat4> skelMats;
        evaluate(*skel, nullptr, skelMats);
        const auto& ssp = layers["species"]["skeleton"];
        for (const char* cat : {"headgear", "top", "hands", "waist", "legs", "feet", "back", "main_hand", "off_hand"})
        {
            if (!ssp.contains(cat) || !ssp[cat].is_array()) continue;
            for (const auto& entry : ssp[cat])
            {
                const std::string sock = entry.value("socket", std::string());
                const std::string mid = entry.value("model", std::string());
                if (mid.empty()) continue;
                INFO("skeleton:" << cat << ":" << entry.value("id", std::string()) << " -> " << mid);
                auto wm = load("assets:/models/" + mid + ".bqmodel");
                REQUIRE(wm);
                std::vector<glm::mat4> bm;
                if (!evaluateBound(*wm, *skel, skelMats, bm))
                {
                    CHECK_FALSE(sock.empty());
                    CHECK(skel->findSocket(sock) != nullptr);
                }
            }
        }
    }
}
