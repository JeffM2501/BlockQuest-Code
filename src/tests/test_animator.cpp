#include <doctest.h>

#include "bq/core/CommandLine.h"
#include "bq/game/GameContent.h"
#include "bq/model/AvatarAnim.h"
#include "bq/model/ModelIcon.h"
#include "bq/net/GameMessages.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/vfs/MemoryFileSource.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

using namespace bq;
using namespace bq::model;

namespace
{

Model makeFigure()
{
    Model m;
    auto add = [&](const char* name, i32 parent, glm::vec3 pos)
    {
        ModelNode n;
        n.name = name;
        n.parent = parent;
        n.position = pos;
        n.primitive = Primitive::Box;
        n.size = glm::vec3(0.2f);
        m.nodes.push_back(n);
    };
    add("root", -1, {0, 0, 0});
    add("torso", 0, {0, 1, 0});
    add("arm_r", 1, {0.3f, 0.4f, 0});
    add("leg_r", 0, {0.1f, 0.8f, 0});
    m.sets.push_back({"upper_body", {1, 2}});
    return m;
}

glm::vec4 rotX(float degrees)
{
    const glm::quat q = glm::angleAxis(glm::radians(degrees), glm::vec3(1, 0, 0));
    return {q.x, q.y, q.z, q.w};
}

// A clip that turns one node about X from 0 to `degrees` over `length`, with an optional event.
Clip turn(const char* name, const char* node, float degrees, float length, bool loop, const char* event = nullptr, float at = 0.0f)
{
    Clip c;
    c.name = name;
    c.length = length;
    c.loop = loop;
    c.tracks.push_back({node, Channel::Rotation, {{0.0f, rotX(0), Ease::Linear}, {length, rotX(degrees), Ease::Linear}}});
    if (event) c.events.push_back({at, event, ""});
    return c;
}

struct Rig
{
    Model model = makeFigure();
    Clip idle = turn("idle", "torso", 2, 2.0f, true);
    Clip walk = turn("walk", "leg_r", 30, 1.0f, true);
    Clip run = turn("run", "leg_r", 60, 0.6f, true);
    Clip attack = turn("attack", "arm_r", 90, 1.0f, false, "hit", 0.5f);
    Clip hit = turn("hit", "torso", -20, 0.3f, false);
    Clip death = turn("death", "root", 90, 1.0f, false);
    ClipSet set;
    Rig()
    {
        for (Clip* c : {&idle, &walk, &run, &attack, &hit, &death}) set.named[c->name] = c;
        set.resolveRoles();
    }
};

float angleX(const NodeTransform& t) { return glm::degrees(2.0f * std::atan2(t.rotation.x, t.rotation.w)); }

} // namespace

TEST_CASE("Clip choice: speed, leaving the ground and the state bits, in priority order")
{
    AvatarInput in;
    CHECK(chooseBase(in).role == ClipRole::Idle);
    in.speed = 2.0f;
    CHECK(chooseBase(in).role == ClipRole::Walk);
    in.speed = 4.5f; // a player's walk speed reads as running
    const BaseChoice run = chooseBase(in);
    CHECK(run.role == ClipRole::Run);
    CHECK(run.speed == doctest::Approx(4.5f / 5.0f));
    in.speed = 50.0f;
    CHECK(chooseBase(in).speed == doctest::Approx(1.6f)); // clamped
    in.airborne = true;
    CHECK(chooseBase(in).role == ClipRole::Jump);
    in.state = net::kStateStunned;
    CHECK(chooseBase(in).role == ClipRole::Idle);
    CHECK(chooseBase(in).speed < 1.0f);
    in.state |= net::kStateBlocking;
    CHECK(chooseBase(in).role == ClipRole::Block);
    in.state |= net::kStateDodging;
    CHECK(chooseBase(in).role == ClipRole::Dodge);
    in.state |= net::kStateDead;
    CHECK(chooseBase(in).role == ClipRole::Death);
    // Casting and wind-up don't change the base: they play on the layer.
    CHECK(chooseBase({0.0f, false, net::kStateCasting | net::kStateWindup}).role == ClipRole::Idle);
}

TEST_CASE("Checking a corpse: crouches down, stays there, gets up; moving and fighting come first")
{
    AvatarInput in;
    in.looting = true;
    CHECK(chooseBase(in).role == ClipRole::Loot);
    in.speed = 2.0f;
    CHECK(chooseBase(in).role == ClipRole::Walk);
    in.speed = 0.0f;
    in.airborne = true;
    CHECK(chooseBase(in).role == ClipRole::Jump);
    in.airborne = false;
    in.state = net::kStateBlocking;
    CHECK(chooseBase(in).role == ClipRole::Block);
    in.state = net::kStateDead;
    CHECK(chooseBase(in).role == ClipRole::Death);

    const Model fig = makeFigure();
    const Clip idle = turn("idle", "torso", 5.0f, 1.0f, true), walk = turn("walk", "leg_r", 30.0f, 1.0f, true);
    const Clip attack = turn("attack", "arm_r", 90.0f, 0.5f, false, "hit", 0.25f);
    const Clip enter = turn("crouch_enter", "leg_r", 60.0f, 0.8f, false), down = turn("loot_loop", "leg_r", 60.0f, 1.0f, true),
               leave = turn("crouch_exit", "leg_r", 60.0f, 0.8f, false);
    ClipSet set;
    for (const Clip* c : {&idle, &walk, &attack, &enter, &down, &leave}) set.named[c->name] = c;
    set.resolveRoles();
    AvatarAnimator a;
    a.setModel(&fig, &set);
    auto run = [&](float seconds, const AvatarInput& i)
    {
        for (float t = 0.0f; t < seconds; t += 0.05f) a.update(0.05f, i);
        return a.animator().baseClip();
    };
    AvatarInput stand, loot, move;
    loot.looting = true;
    move.looting = true;
    move.speed = 2.0f;
    CHECK(run(0.3f, stand) == &idle);
    CHECK(run(0.1f, loot) == &enter);
    CHECK(run(1.0f, loot) == &down);
    CHECK(run(3.0f, loot) == &down);
    CHECK(run(0.1f, stand) == &leave);
    CHECK(run(1.0f, stand) == &idle);
    // Walking off with the window still open: no getting up first. Stopping there crouches again.
    run(1.0f, loot);
    CHECK(run(0.1f, move) == &walk);
    CHECK(run(0.1f, loot) == &enter);
    // A swing beside the open corpse is done standing.
    run(1.0f, loot);
    a.action(ClipRole::Attack);
    CHECK(run(0.1f, loot) == &leave);
    CHECK(run(1.5f, loot) == &down);
    // Seen for the first time already crouched: down there at once.
    AvatarAnimator late;
    late.setModel(&fig, &set);
    late.update(0.0f, loot);
    CHECK(late.animator().baseClip() == &down);
    // Without the searching clip: the plain crouch.
    Clip plainCrouch = down;
    plainCrouch.name = "crouch_idle_loop";
    ClipSet old = set;
    old.named.erase("loot_loop");
    old.named[plainCrouch.name] = &plainCrouch;
    old.resolveRoles();
    AvatarAnimator crouched;
    crouched.setModel(&fig, &old);
    crouched.update(0.0f, loot);
    CHECK(crouched.animator().baseClip() == &plainCrouch);
    // A model without the clips just stands.
    ClipSet bare;
    bare.named["idle"] = &idle;
    bare.resolveRoles();
    AvatarAnimator plain;
    plain.setModel(&fig, &bare);
    plain.update(0.1f, loot);
    CHECK(plain.animator().baseClip() == &idle);
}

TEST_CASE("Wind-up scaling: the hit event lands when the server's swing does")
{
    Rig r;
    CHECK(fitSpeed(r.attack, 0.25f) == doctest::Approx(2.0f)); // hit at 0.5 s, wind-up 0.25 s
    CHECK(fitSpeed(r.attack, 1.0f) == doctest::Approx(0.5f));
    CHECK(fitSpeed(r.idle, 1.0f) == doctest::Approx(2.0f));  // no hit event: the clip's end
    CHECK(fitSpeed(r.attack, 0.0f) == doctest::Approx(1.0f)); // nothing to fit
    CHECK(fitSpeed(r.attack, 0.01f) == doctest::Approx(4.0f)); // clamped
    CHECK(fitSpeed(r.attack, 100.0f) == doctest::Approx(0.25f));

    // The windup bit's rising edge starts the attack on the layer, fitted to CreatureDef::windup.
    AvatarAnimator a;
    a.setModel(&r.model, &r.set);
    AvatarInput in;
    in.windup = 0.25f;
    a.update(0.0f, in);
    in.state = net::kStateWindup;
    a.update(1.0f / 60.0f, in);
    REQUIRE(a.animator().layerClip() == &r.attack);
    // 0.25 s after the edge the swing is at its hit: the arm at about 45 degrees (half way).
    for (int i = 0; i < 14; ++i) a.update(1.0f / 60.0f, in);
    const float arm = angleX(a.pose()[2]);
    CHECK(arm == doctest::Approx(45.0f).epsilon(0.12));
    // Holding the bit doesn't restart it; the clip ends and the layer fades.
    for (int i = 0; i < 120; ++i) a.update(1.0f / 60.0f, in);
    CHECK(a.animator().layerClip() == nullptr);
}

TEST_CASE("Avatar animator: walk to run, hits and actions on the layer, death holds")
{
    Rig r;
    AvatarAnimator a;
    a.setModel(&r.model, &r.set);
    AvatarInput in;
    a.update(0.0f, in);
    CHECK(a.baseRole() == ClipRole::Idle);
    CHECK(a.animator().baseClip() == &r.idle);
    in.speed = 2.0f;
    a.update(0.1f, in);
    CHECK(a.animator().baseClip() == &r.walk);
    in.speed = 6.0f;
    a.update(0.1f, in);
    CHECK(a.animator().baseClip() == &r.run);

    // Moving, an action plays on the upper body: the leg keeps running.
    a.action(ClipRole::Attack);
    for (int i = 0; i < 20; ++i) a.update(1.0f / 60.0f, in);
    CHECK(a.animator().layerClip() == &r.attack);
    CHECK(std::abs(angleX(a.pose()[2])) > 5.0f); // the arm swings
    CHECK(std::abs(angleX(a.pose()[3])) > 1.0f); // the leg runs (not under the mask)
    // A hit doesn't cut an action short.
    a.hit();
    CHECK(a.animator().layerClip() == &r.attack);
    for (int i = 0; i < 90; ++i) a.update(1.0f / 60.0f, in);
    a.hit();
    CHECK(a.animator().layerClip() == &r.hit);
    // Shoot and cast use the attack when a model has neither.
    for (int i = 0; i < 60; ++i) a.update(1.0f / 60.0f, in);
    a.action(ClipRole::Cast, 2.0f);
    CHECK(a.animator().layerClip() == &r.attack);

    // Death: the clip plays once and holds its last frame; actions are ignored after it.
    in.state = net::kStateDead;
    for (int i = 0; i < 120; ++i) a.update(1.0f / 60.0f, in);
    CHECK(a.baseRole() == ClipRole::Death);
    CHECK(a.animator().baseTime() == doctest::Approx(r.death.length));
    CHECK(angleX(a.pose()[0]) == doctest::Approx(90.0f).epsilon(0.02));
    a.action(ClipRole::Attack);
    a.update(0.1f, in);
    CHECK(a.animator().layerWeight() == doctest::Approx(0.0f));

    // Seen for the first time already dead: lying down at once.
    AvatarAnimator b;
    b.setModel(&r.model, &r.set);
    b.update(0.0f, in);
    CHECK(angleX(b.pose()[0]) == doctest::Approx(90.0f).epsilon(0.02));
}

TEST_CASE("Distance detail: far avatars sample their pose less often")
{
    CHECK(sampleInterval(5.0f) == 0.0f);
    CHECK(sampleInterval(40.0f) > 0.0f);
    CHECK(sampleInterval(80.0f) > sampleInterval(40.0f));
    CHECK(sampleInterval(200.0f) >= sampleInterval(80.0f));

    Rig r;
    auto updatesOverASecond = [&](float distance)
    {
        AvatarAnimator a;
        a.setModel(&r.model, &r.set);
        AvatarInput in;
        in.speed = 2.0f;
        for (int i = 0; i < 60; ++i) a.update(1.0f / 60.0f, in, distance);
        return a.poseUpdates();
    };
    CHECK(updatesOverASecond(5.0f) == 60);
    const u32 mid = updatesOverASecond(40.0f), far = updatesOverASecond(200.0f);
    CHECK(mid <= 21);
    CHECK(far <= 6);
    CHECK(far >= 4);
    // The time between samples isn't lost: a far avatar's walk trails a near one's by at most
    // one interval.
    AvatarAnimator nearA, farA;
    nearA.setModel(&r.model, &r.set);
    farA.setModel(&r.model, &r.set);
    AvatarInput in;
    in.speed = 2.0f;
    for (int i = 0; i < 60; ++i)
    {
        nearA.update(1.0f / 60.0f, in, 5.0f);
        farA.update(1.0f / 60.0f, in, 200.0f);
    }
    const float lag = nearA.animator().baseTime() - farA.animator().baseTime();
    CHECK(lag >= -1e-4f);
    CHECK(lag <= sampleInterval(200.0f) * (2.0f / 2.2f) + 1e-3f); // walk plays at 2 / 2.2 speed
    CHECK(nearA.matrices().size() == r.model.nodes.size());
}

TEST_CASE("Real assets: the library finds every model's clips, own folder first")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}, nullptr, vfs::AssetMode::Loose));
    ModelLibrary lib(assets.vfs);
    const Model* player = lib.model("humanoid");
    REQUIRE(player);
    CHECK(lib.model("humanoid") == player); // cached
    CHECK(lib.model("no_such_model") == nullptr);
    const ClipSet* set = lib.clips("humanoid");
    REQUIRE(set);
    for (size_t i = 0; i < kClipRoleCount; ++i) CHECK_MESSAGE(set->roles[i], clipRoleName(static_cast<ClipRole>(i)));

    // The boss: its own slam, the humanoid set for the rest.
    const ClipSet* boss = lib.clips("bone_warden");
    REQUIRE(boss);
    CHECK(boss->find("slam"));
    CHECK(boss->get(ClipRole::Idle) == set->get(ClipRole::Idle));
    // Dummies: only their wobble.
    const ClipSet* dummy = lib.clips("armored_dummy", {"training_dummy"});
    REQUIRE(dummy);
    CHECK(dummy->get(ClipRole::Hit));
    CHECK_FALSE(dummy->get(ClipRole::Walk));

    // A player animates on the real clips, and clear() hands out fresh ones (hot reload).
    AvatarAnimator a;
    a.setModel(player, set);
    AvatarInput in;
    in.speed = 4.5f;
    for (int i = 0; i < 30; ++i) a.update(1.0f / 60.0f, in);
    CHECK(a.animator().baseClip() == set->get(ClipRole::Run));
    const u32 gen = lib.generation();
    lib.clear();
    CHECK(lib.generation() != gen);
    CHECK(lib.model("humanoid"));

    // Every creature's model and clip folders resolve to something it can play.
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    for (const auto& c : content->combat.creatures())
    {
        INFO(c.id);
        REQUIRE_FALSE(c.model.empty());
        const Model* m = lib.model(c.model);
        REQUIRE(m);
        const ClipSet* cs = lib.clips(c.model, c.clips);
        REQUIRE(cs);
        CHECK(cs->get(ClipRole::Hit));
        for (const auto& [name, clip] : cs->named)
        {
            const ClipBinding b = bindClip(*clip, *m);
            CHECK_MESSAGE(b.missing.size() < b.trackNode.size(), name); // the clip moves something on this model
        }
    }
}

TEST_CASE("Content: model references resolve; a missing one is refused")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}, nullptr, vfs::AssetMode::Loose));
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    CHECK(content->config.playerModel == "humanoid");
    for (const auto& p : content->items.parts())
    {
        INFO(p.id);
        CHECK(p.model.empty() == p.visuals.empty()); // every part that shows has a model
        if (!p.model.empty()) CHECK(assets.vfs.exists("assets:/models/" + p.model + ".bqmodel"));
    }
    CHECK(content->items.part("blade")->socket == "hand_r");
    CHECK(content->items.part("helm_shell")->socket == "head");
    CHECK(content->combat.ability("cleaving_slam")->anim == "slam");

    // The same assets with game.json naming a model that isn't there.
    auto gameJson = assets.vfs.readText("assets:/data/game.json");
    REQUIRE(gameJson);
    std::string bad = *gameJson;
    const auto at = bad.find("\"humanoid\"");
    REQUIRE(at != std::string::npos);
    bad.replace(at, std::string_view("\"humanoid\"").size(), "\"nobody\"");
    auto overlay = std::make_unique<vfs::MemoryFileSource>("bad game.json");
    overlay->addText("data/game.json", bad);
    assets.vfs.mount("assets", std::move(overlay), 1000);
    CHECK_FALSE(loadGameContent(assets.vfs, &err));
    CHECK(err.find("nobody") != std::string::npos);
}

TEST_CASE("Model icons: framed, outlined, transparent around the shape")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}, nullptr, vfs::AssetMode::Loose));
    ModelLibrary lib(assets.vfs);
    const Model* blade = lib.model("parts/blade");
    const Model* hilt = lib.model("parts/hilt");
    REQUIRE(blade);
    REQUIRE(hilt);
    IconPart parts[2];
    parts[0].model = blade;
    parts[0].slotColors = blade->slotColors;
    parts[0].slotColors[static_cast<size_t>(MaterialSlot::Material)] = 0xD02020FFu; // a red metal
    parts[1].model = hilt;
    parts[1].slotColors = hilt->slotColors;
    constexpr i32 kSize = 48;
    const auto px = renderModelIcon(parts, kSize, IconView::Weapon);
    REQUIRE(px.size() == static_cast<size_t>(kSize * kSize * 4));
    auto at = [&](i32 x, i32 y)
    { return &px[static_cast<size_t>(y * kSize + x) * 4]; };
    CHECK(at(0, 0)[3] == 0); // corners are empty
    CHECK(at(kSize - 1, 0)[3] == 0);
    size_t opaque = 0, red = 0;
    i32 minX = kSize, maxX = -1, minY = kSize, maxY = -1;
    for (i32 y = 0; y < kSize; ++y)
        for (i32 x = 0; x < kSize; ++x)
        {
            const u8* p = at(x, y);
            if (p[3] < 200) continue;
            ++opaque;
            if (p[0] > 120 && p[1] < 80) ++red;
            minX = std::min(minX, x);
            maxX = std::max(maxX, x);
            minY = std::min(minY, y);
            maxY = std::max(maxY, y);
        }
    CHECK(opaque > 60);
    CHECK(red > 20); // the material colour reaches the blade
    CHECK(std::max(maxX - minX, maxY - minY) >= kSize * 3 / 4); // framed to fill the icon
    // The sword leans: its top end is to the right of its bottom end.
    i32 topX = 0, bottomX = 0;
    for (i32 x = 0; x < kSize; ++x)
    {
        if (at(x, minY)[3] >= 200) topX = x;
        if (at(x, maxY)[3] >= 200) bottomX = x;
    }
    CHECK(topX > bottomX);
    CHECK(renderModelIcon({}, kSize).empty()); // nothing to draw
}

TEST_CASE("Model icons: a portrait draws only the chosen nodes, with face images on their faces")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}, nullptr, vfs::AssetMode::Loose));
    ModelLibrary lib(assets.vfs);
    const Model* body = lib.model("humanoid");
    REQUIRE(body);
    std::vector<u8> only(body->nodes.size(), 0);
    for (size_t i = 0; i < body->nodes.size(); ++i) only[i] = body->nodes[i].name == "head";
    REQUIRE(std::find(only.begin(), only.end(), u8{1}) != only.end());
    // A green image on the head's front (-Z), as the Character window's preview puts a look there.
    constexpr i32 kTex = 8;
    std::vector<u8> green(kTex * kTex * 4);
    for (size_t i = 0; i < green.size(); i += 4)
    {
        green[i] = 20;
        green[i + 1] = 220;
        green[i + 2] = 40;
        green[i + 3] = 255;
    }
    const IconFaceImage face{"head", 5, green.data(), kTex};
    IconPart part;
    part.model = body;
    part.slotColors = body->slotColors;
    part.only = only;
    constexpr i32 kSize = 64;
    auto greenCount = [&](const std::vector<u8>& px)
    {
        size_t n = 0;
        for (size_t i = 0; i + 3 < px.size(); i += 4)
            if (px[i + 3] >= 200 && px[i + 1] > 120 && px[i] < 80 && px[i + 2] < 90) ++n;
        return n;
    };
    const auto plain = renderModelIcon(std::span<const IconPart>(&part, 1), kSize, IconView::Portrait);
    REQUIRE(plain.size() == static_cast<size_t>(kSize * kSize * 4));
    CHECK(greenCount(plain) == 0);
    part.faceImages = std::span<const IconFaceImage>(&face, 1);
    const auto painted = renderModelIcon(std::span<const IconPart>(&part, 1), kSize, IconView::Portrait);
    CHECK(greenCount(painted) > static_cast<size_t>(kSize * kSize / 8)); // the front faces the viewer
    // With no node chosen there is nothing to draw.
    std::fill(only.begin(), only.end(), u8{0});
    CHECK(renderModelIcon(std::span<const IconPart>(&part, 1), kSize, IconView::Portrait).empty());
}

TEST_CASE("Model icons: a flat plane with an alpha-cutout texture renders cleanly from both sides")
{
    // A 16 x 16 cutout texture: top half transparent, bottom half solid red.
    TileImage img{"cutout_hair", 16, 16, std::vector<u8>(16 * 16 * 4, 0)};
    for (i32 y = 8; y < 16; ++y)
        for (i32 x = 0; x < 16; ++x)
        {
            u8* p = &img.rgba[static_cast<size_t>((y * 16 + x) * 4)];
            p[0] = 220;
            p[1] = 40;
            p[2] = 40;
            p[3] = 255;
        }
    auto atlas = packModelTextures({img}, 256);
    REQUIRE(atlas);

    auto makePlane = [&](float pitchDeg)
    {
        Model m;
        m.textures = {"cutout_hair"};
        ModelNode root;
        root.name = "root";
        m.nodes.push_back(root);
        ModelNode p;
        p.name = "hair";
        p.parent = 0;
        p.primitive = Primitive::Plane;
        p.size = {1.0f, 0.0f, 1.0f}; // flat plane (size.y == 0)
        p.rotation = glm::angleAxis(glm::radians(pitchDeg), glm::vec3(1, 0, 0));
        p.faceTexture[2] = {0, 0, {0, 0, 1, 1}}; // front only: back mirrors automatically
        m.nodes.push_back(p);
        return m;
    };

    constexpr i32 kSize = 32;
    auto countRed = [&](const std::vector<u8>& px)
    {
        size_t n = 0;
        for (size_t i = 0; i + 3 < px.size(); i += 4)
            if (px[i + 3] >= 200 && px[i] > 100 && px[i + 1] < 80) ++n;
        return n;
    };

    // Front (+Y) facing camera and flipped 180 degrees so Back (-Y) faces camera.
    for (float pitch : {0.0f, 180.0f})
    {
        const Model m = makePlane(pitch);
        IconPart part{&m, glm::mat4(1.0f), m.slotColors};
        const auto px = renderModelIcon(std::span<const IconPart>(&part, 1), kSize, IconView::Object, &*atlas);
        REQUIRE(px.size() == static_cast<size_t>(kSize * kSize * 4));
        const size_t red = countRed(px);
        CHECK(red > 40);
        // Half the quad is cut out by alpha, so far less than the whole icon is opaque red.
        CHECK(red < static_cast<size_t>(kSize * kSize / 2));
    }
}

TEST_CASE("Gather and craft clips: every skill resolves to a bound humanoid clip and loops/stops cleanly")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}, nullptr, vfs::AssetMode::Loose));
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    ModelLibrary lib(assets.vfs);
    const Model* player = lib.model("humanoid");
    const ClipSet* set = lib.clips("humanoid");
    REQUIRE(player);
    REQUIRE(set);

    CHECK(gatherClipForSkill("mining") == "gather_mine");
    CHECK(gatherClipForSkill("woodcutting") == "gather_chop");
    CHECK(gatherClipForSkill("foraging") == "gather_forage");
    CHECK(craftClipForSkill("smithing") == "craft_smith");
    CHECK(craftClipForSkill("carpentry") == "craft_carpentry");
    CHECK(craftClipForSkill("tailoring") == "craft_tailor");
    CHECK(craftClipForSkill("enchanting") == "craft_enchant");
    CHECK(craftClipForSkill("cooking") == "craft_cook");
    CHECK(craftClipForSkill("alchemy") == "craft_alchemy");

    for (const auto& s : content->skills.skills())
    {
        const bool isGather = s.kind == "gathering";
        const std::string_view clipName = isGather ? gatherClipForSkill(s.id) : craftClipForSkill(s.id);
        INFO(s.id << " -> " << clipName);
        const Clip* c = set->find(clipName);
        REQUIRE(c);
        CHECK(c->loop == isGather);
        const ClipBinding b = bindClip(*c, *player);
        CHECK(b.missing.empty());
        CHECK(b.trackNode.size() > 0);
    }

    // Checking a corpse crouches (chooseBase's Loot role): the feet stay on the ground, so the body goes down,
    // and while searching both hands are near the ground in front (-Z).
    const auto nodeAt = [&](const Pose& pose, const char* node)
    {
        std::vector<glm::mat4> mats;
        evaluate(*player, &pose, mats);
        for (size_t n = 0; n < player->nodes.size(); ++n)
            if (player->nodes[n].name == node) return glm::vec3(mats[n][3]);
        FAIL(node);
        return glm::vec3(0.0f);
    };
    const Pose rest = restPose(*player);
    const float ankle = nodeAt(rest, "foot_l").y, hips = nodeAt(rest, "hips").y;
    for (const char* name : {"crouch_enter", "crouch_idle_loop", "crouch_exit", "loot_loop"})
    {
        const Clip* c = set->find(name);
        REQUIRE_MESSAGE(c, name);
        CHECK(c->loop == std::string_view(name).ends_with("_loop"));
        const ClipBinding binding = bindClip(*c, *player);
        CHECK(binding.missing.empty());
        for (int i = 0; i <= 10; ++i)
        {
            CAPTURE(name);
            CAPTURE(i);
            Pose pose;
            samplePose(*c, binding, *player, c->length * 0.1f * static_cast<float>(i) * 0.999f, pose);
            for (const char* foot : {"foot_l", "foot_r"}) CHECK(std::abs(nodeAt(pose, foot).y - ankle) < 0.08f);
            if (!c->loop) continue;
            CHECK(nodeAt(pose, "hips").y < hips - 0.35f);
            if (std::string_view(name) != "loot_loop") continue;
            for (const char* hand : {"hand_l", "hand_r"})
            {
                CHECK(nodeAt(pose, hand).y < 0.4f);
                CHECK(nodeAt(pose, hand).z < nodeAt(pose, "hips").z - 0.25f);
            }
        }
    }
    CHECK(set->get(ClipRole::Loot) == set->find("loot_loop"));
    // The clips imported from glTF have their hips' movement: the lower ankle is where it is standing, not in the air.
    for (const char* name : {"crouch_fwd_loop", "crouch_left_loop", "driving_loop", "idle_tired_loop", "push_loop", "sitting_idle_loop", "sitting_talking_loop", "sword_idle"})
    {
        CAPTURE(name);
        const Clip* c = set->find(name);
        REQUIRE(c);
        Pose pose;
        samplePose(*c, bindClip(*c, *player), *player, c->length * 0.5f, pose);
        CHECK(std::abs(std::min(nodeAt(pose, "foot_l").y, nodeAt(pose, "foot_r").y) - ankle) < 0.08f);
        CHECK(nodeAt(pose, "hips").y < hips - 0.08f);
    }

    // Looping gather action keeps playing while held, doesn't restart each frame, and fades out when cleared.
    AvatarAnimator a;
    a.setModel(player, set);
    AvatarInput in;
    const Clip* mine = set->find("gather_mine");
    REQUIRE(mine);
    a.update(0.0f, in);
    a.setLoopAction(mine);
    std::vector<Animator::Fired> fired;
    for (int i = 0; i < 90; ++i) // 1.5s -> passes the 0.5s hit event and wraps past 1.0s
    {
        a.setLoopAction(mine); // idempotent per-frame call
        a.update(1.0f / 60.0f, in, 0.0f, &fired);
    }
    CHECK(a.animator().layerClip() == mine);
    CHECK(a.animator().layerWeight() == doctest::Approx(1.0f));
    const bool sawHit = std::any_of(fired.begin(), fired.end(), [](const Animator::Fired& f)
    { return f.layer && f.event && f.event->name == "hit"; });
    CHECK(sawHit);

    a.setLoopAction(nullptr);
    for (int i = 0; i < 20; ++i) a.update(1.0f / 60.0f, in);
    CHECK(a.animator().layerClip() == nullptr);
}
