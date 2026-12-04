#include <doctest.h>

#include "bq/core/CommandLine.h"
#include "bq/model/Animation.h"
#include "bq/vfs/AssetSystem.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <optional>

using namespace bq;
using namespace bq::model;

namespace
{

Model makeLegs()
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

Key key(float t, glm::vec4 v, Ease e = Ease::Linear) { return Key{t, v, e}; }
glm::vec4 rotKey(float degreesAboutX)
{
    const glm::quat q = glm::angleAxis(glm::radians(degreesAboutX), glm::vec3(1, 0, 0));
    return {q.x, q.y, q.z, q.w};
}
float angleX(const glm::quat& q) { return glm::degrees(2.0f * std::atan2(q.x, q.w)); }

Clip swing(bool loop = true)
{
    Clip c;
    c.name = "swing";
    c.length = 1.0f;
    c.loop = loop;
    c.tracks.push_back({"arm_r", Channel::Rotation, {key(0.0f, rotKey(0)), key(0.5f, rotKey(90)), key(1.0f, rotKey(0))}});
    c.tracks.push_back({"leg_r", Channel::Position, {key(0.0f, {0, 0, 0, 0}), key(1.0f, {0, 0, 1, 0})}});
    c.events.push_back({0.0f, "footstep", "left"});
    c.events.push_back({0.5f, "hit", ""});
    return c;
}

} // namespace

TEST_CASE("Track sampling: at, between and past keys, every easing")
{
    Track t{"leg_r", Channel::Position, {key(1.0f, {0, 0, 0, 0}), key(3.0f, {4, 0, 0, 0})}};
    CHECK(sampleTrack(t, 0.0f).x == doctest::Approx(0.0f)); // before the first key
    CHECK(sampleTrack(t, 9.0f).x == doctest::Approx(4.0f)); // after the last
    CHECK(sampleTrack(t, 1.0f).x == doctest::Approx(0.0f));
    CHECK(sampleTrack(t, 2.0f).x == doctest::Approx(2.0f)); // linear
    t.keys[0].ease = Ease::Step;
    CHECK(sampleTrack(t, 2.9f).x == doctest::Approx(0.0f));
    t.keys[0].ease = Ease::EaseInOut;
    CHECK(sampleTrack(t, 1.5f).x == doctest::Approx(4.0f * 0.15625f)); // smoothstep(0.25)
    CHECK(sampleTrack(t, 2.0f).x == doctest::Approx(2.0f));
    // Cubic passes through its keys and, with neighbours on a line, stays on it.
    t.keys = {key(0, {0, 0, 0, 0}, Ease::Cubic), key(1, {1, 0, 0, 0}, Ease::Cubic), key(2, {2, 0, 0, 0}, Ease::Cubic), key(3, {3, 0, 0, 0})};
    CHECK(sampleTrack(t, 1.0f).x == doctest::Approx(1.0f));
    CHECK(sampleTrack(t, 1.5f).x == doctest::Approx(1.5f));
    // Empty tracks are the identity.
    CHECK(sampleTrack(Track{"x", Channel::Scale, {}}, 0.5f) == glm::vec4(1, 1, 1, 0));
}

TEST_CASE("Rotation keys blend on the short arc and stay unit length")
{
    Track t{"arm_r", Channel::Rotation, {key(0, rotKey(10)), key(1, -rotKey(30))}}; // -q is the same rotation
    const glm::vec4 mid = sampleTrack(t, 0.5f);
    CHECK(glm::length(mid) == doctest::Approx(1.0f));
    CHECK(std::abs(angleX(glm::quat(mid.w, mid.x, mid.y, mid.z))) == doctest::Approx(20.0f).epsilon(0.01));
    t.keys[0].ease = Ease::Cubic;
    const glm::vec4 c = sampleTrack(t, 0.5f);
    CHECK(glm::length(c) == doctest::Approx(1.0f));
}

TEST_CASE("Clip time loops or clamps; poses are relative to the rest pose")
{
    const Model m = makeLegs();
    Clip c = swing();
    CHECK(clipTime(c, 1.25f) == doctest::Approx(0.25f));
    CHECK(clipTime(c, -0.25f) == doctest::Approx(0.75f));
    c.loop = false;
    CHECK(clipTime(c, 1.25f) == doctest::Approx(1.0f));

    const auto b = bindClip(c, m);
    CHECK(b.missing.empty());
    Pose p;
    samplePose(c, b, m, 0.5f, p);
    CHECK(angleX(p[2].rotation) == doctest::Approx(90.0f));
    CHECK(p[3].position.z == doctest::Approx(0.5f));
    CHECK(p[3].position.y == doctest::Approx(0.8f)); // rest + offset
    CHECK(p[1].position.y == doctest::Approx(1.0f)); // untouched node keeps its rest
}

TEST_CASE("Clips bind by node name and list missing nodes")
{
    Model other = makeLegs();
    other.nodes[3].name = "tail";
    const Clip c = swing();
    const auto b = bindClip(c, other);
    REQUIRE(b.missing.size() == 1);
    CHECK(b.missing[0] == "leg_r");
    CHECK(b.trackNode[1] == -1);
    Pose p;
    samplePose(c, b, other, 0.5f, p); // a missing node is skipped, not a crash
    CHECK(p.size() == 4);
}

TEST_CASE("Pose blending with and without a mask")
{
    const Model m = makeLegs();
    Pose a = restPose(m), b = restPose(m);
    b[2].position.x = 1.3f;
    b[3].position.x = 1.1f;
    Pose full = a;
    blendPoses(full, b, 0.5f);
    CHECK(full[2].position.x == doctest::Approx(0.8f));
    const std::vector<u8> mask{0, 1, 1, 0};
    Pose masked = a;
    blendPoses(masked, b, 1.0f, mask);
    CHECK(masked[2].position.x == doctest::Approx(1.3f));
    CHECK(masked[3].position.x == doctest::Approx(0.1f));
}

TEST_CASE("Events fire once per pass, including across loops and big steps")
{
    const Clip c = swing();
    std::vector<const ClipEvent*> ev;
    collectEvents(c, -1.0f, 0.1f, 0, ev); // just started: the time-0 event fires
    REQUIRE(ev.size() == 1);
    CHECK(ev[0]->name == "footstep");
    ev.clear();
    collectEvents(c, 0.4f, 0.6f, 0, ev);
    REQUIRE(ev.size() == 1);
    CHECK(ev[0]->name == "hit");
    ev.clear();
    collectEvents(c, 0.6f, 0.1f, 1, ev); // wrapped: footstep at 0 again, hit not
    REQUIRE(ev.size() == 1);
    CHECK(ev[0]->name == "footstep");
    ev.clear();
    collectEvents(c, 0.6f, 0.1f, 3, ev); // two whole extra loops
    CHECK(ev.size() == 5);
}

TEST_CASE("Animator: cross-fades, masked layers and events")
{
    const Model m = makeLegs();
    const Clip walk = swing();
    Clip wave;
    wave.name = "wave";
    wave.length = 0.4f;
    wave.tracks.push_back({"arm_r", Channel::Position, {key(0, {0, 1, 0, 0}), key(0.4f, {0, 1, 0, 0})}});
    wave.tracks.push_back({"leg_r", Channel::Position, {key(0, {0, 5, 0, 0}), key(0.4f, {0, 5, 0, 0})}});

    Animator a;
    a.setModel(&m);
    std::vector<Animator::Fired> fired;
    a.play(&walk, 0.0f);
    a.update(0.25f, &fired);
    REQUIRE(fired.size() == 1);
    CHECK(fired[0].event->name == "footstep");
    CHECK(angleX(a.pose()[2].rotation) == doctest::Approx(45.0f).epsilon(0.02));
    fired.clear();
    a.update(0.5f, &fired); // 0.25 -> 0.75 passes the hit
    REQUIRE(fired.size() == 1);
    CHECK(fired[0].event->name == "hit");

    // A layer only on the upper body: the arm moves up, the leg ignores the layer.
    a.playLayer(&wave, m.findSet("upper_body"), 0.0f);
    a.update(0.1f);
    CHECK(a.pose()[2].position.y == doctest::Approx(1.4f));
    CHECK(a.pose()[3].position.y == doctest::Approx(0.8f));
    // The layer doesn't loop: it ends and fades out by itself.
    for (int i = 0; i < 10; ++i) a.update(0.1f);
    CHECK(a.layerClip() == nullptr);
    CHECK(a.pose()[2].position.y == doctest::Approx(0.4f));

    // Cross-fade to rest over 0.2 s: halfway there after 0.1 s.
    Clip hold;
    hold.name = "hold";
    hold.length = 1.0f;
    hold.loop = true;
    hold.tracks.push_back({"leg_r", Channel::Position, {key(0, {0, 0, 2, 0})}});
    Animator b;
    b.setModel(&m);
    b.play(&hold, 0.0f);
    b.update(0.01f);
    CHECK(b.pose()[3].position.z == doctest::Approx(2.0f));
    b.play(nullptr, 0.2f);
    b.update(0.1f);
    CHECK(b.pose()[3].position.z == doctest::Approx(1.0f));
    b.update(0.2f);
    CHECK(b.pose()[3].position.z == doctest::Approx(0.0f));
    // Playing the clip that's already on doesn't restart it.
    b.play(&hold, 0.0f);
    b.update(0.3f);
    const float t = b.baseTime();
    b.play(&hold, 0.0f);
    CHECK(b.baseTime() == doctest::Approx(t));
}

TEST_CASE("Clip files round-trip and the reader refuses bad ones")
{
    const Clip c = swing();
    CHECK(validate(c).empty());
    const auto bytes = writeClip(c);
    auto r = readClip(bytes);
    REQUIRE_MESSAGE(r.clip, r.error);
    CHECK(*r.clip == c);
    CHECK(writeClip(*r.clip) == bytes);

    CHECK(readClip(std::vector<u8>{'B', 'Q', 'M', 'D'}).error.find("BQAN") != std::string::npos);
    CHECK(readClip(std::vector<u8>(bytes.begin(), bytes.end() - 2)).error.find("truncated") != std::string::npos);
    Clip bad = swing();
    std::swap(bad.tracks[0].keys[0], bad.tracks[0].keys[1]);
    CHECK(readClip(writeClip(bad)).error.find("out of order") != std::string::npos);
    bad = swing();
    bad.tracks[1].keys[1].time = 4.0f;
    CHECK(readClip(writeClip(bad)).error.find("outside the clip") != std::string::npos);
    bad = swing();
    bad.tracks.push_back(bad.tracks[0]);
    CHECK(readClip(writeClip(bad)).error.find("duplicate") != std::string::npos);
    bad = swing();
    bad.tracks[0].keys[1].value = {0, 0, 0, 3};
    CHECK(readClip(writeClip(bad)).error.find("unit quaternion") != std::string::npos);
    bad = swing();
    bad.length = 0.0f;
    CHECK(!validate(bad).empty());
    bad = swing();
    bad.events[0].time = 0.9f;
    CHECK(validate(bad).find("sorted") != std::string::npos);

    bool ok = false;
    const auto text = dumpAssetJson(bytes, &ok);
    CHECK(ok);
    CHECK(text.find("\"footstep\"") != std::string::npos);
}

TEST_CASE("Clip JSON imports back to the same clip; euler keys and errors")
{
    Clip c = swing();
    c.events.insert(c.events.begin() + 1, {0.25f, "footstep", "l"}); // events stay in time order
    auto back = parseClipJson(dumpClipJson(c));
    REQUIRE_MESSAGE(back.clip, back.error);
    CHECK(*back.clip == c);
    CHECK(writeClip(*back.clip) == writeClip(c));

    auto e = parseClipJson(R"({"name": "nod", "length": 1, "tracks": [{"node": "head", "channel": "rotation",
        "keys": [{"t": 0, "e": [0, 0, 0]}, {"t": 1, "e": [90, 0, 0], "ease": "step"}]}]})");
    REQUIRE_MESSAGE(e.clip, e.error);
    const Key& k = e.clip->tracks[0].keys[1];
    CHECK(k.ease == Ease::Step);
    const glm::quat q(k.value.w, k.value.x, k.value.y, k.value.z);
    CHECK(glm::length(q * glm::vec3(0, 1, 0) - glm::vec3(0, 0, 1)) < 1e-4f); // +X turns +Y toward +Z
    CHECK(e.clip->tracks[0].keys[0].ease == Ease::Linear);

    CHECK(parseClipJson("3").error == "not a JSON object");
    CHECK(parseClipJson(R"({"tracks": [{"node": "a", "channel": "wobble", "keys": []}]})").error.find("unknown channel") != std::string::npos);
    CHECK(parseClipJson(R"({"tracks": [{"node": "a", "channel": "position", "keys": [{"t": 0, "v": [1, 2]}]}]})").error.find("needs 3") != std::string::npos);
    CHECK(!parseClipJson(R"({"length": 1, "tracks": [{"node": "a", "channel": "position", "keys": [{"t": 0.5, "v": [0, 0, 0]}, {"t": 0.2, "v": [0, 0, 0]}]}]})").clip);
}

TEST_CASE("Real assets: starter clips retarget onto every humanoid and carry their events")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}, nullptr, vfs::AssetMode::Loose));
    auto clipAt = [&](const std::string& id) -> std::optional<Clip>
    {
        auto bytes = assets.vfs.read("assets:/animations/" + id + ".bqanim");
        if (!bytes) return std::nullopt;
        return readClip(*bytes).clip;
    };
    const char* kClips[] = {"idle", "walk", "run", "jump", "attack", "shoot", "cast", "block", "dodge", "hit", "death"};
    std::vector<Clip> clips;
    for (const char* name : kClips)
    {
        auto c = clipAt(std::string("humanoid/") + name);
        REQUIRE_MESSAGE(c, name);
        CHECK(c->name == name);
        clips.push_back(*c);
    }
    for (const char* id : {"humanoid", "bandit", "bandit_archer", "brute", "skeleton", "skeleton_archer", "bone_mage", "grave_acolyte", "bone_warden",
             "trader_npc", "keeper_npc"})
    {
        auto bytes = assets.vfs.read(std::string("assets:/models/") + id + ".bqmodel");
        REQUIRE(bytes);
        auto m = readModel(*bytes);
        REQUIRE(m.model);
        for (const auto& c : clips)
        {
            INFO(id << " " << c.name);
            CHECK(bindClip(c, *m.model).missing.empty());
        }
    }
    auto byName = [&](const char* n) -> const Clip&
    { return *std::find_if(clips.begin(), clips.end(), [&](const Clip& c)
      { return c.name == n; }); };
    for (const char* n : {"idle", "walk", "run", "block"}) CHECK_MESSAGE(byName(n).loop, n);
    for (const char* n : {"jump", "attack", "shoot", "cast", "dodge", "hit", "death"}) CHECK_MESSAGE(!byName(n).loop, n);
    auto hasEvent = [](const Clip& c, const char* name)
    { return std::any_of(c.events.begin(), c.events.end(), [&](const ClipEvent& e)
      { return e.name == name; }); };
    CHECK(hasEvent(byName("walk"), "footstep"));
    CHECK(hasEvent(byName("run"), "footstep"));
    CHECK(hasEvent(byName("attack"), "hit"));
    CHECK(hasEvent(byName("shoot"), "hit"));
    CHECK(hasEvent(byName("cast"), "cast_release"));

    // A looping clip ends where it starts, so it loops without a pop.
    for (const char* n : {"idle", "walk", "run", "block"})
        for (const auto& t : byName(n).tracks) CHECK_MESSAGE(glm::length(t.keys.front().value - t.keys.back().value) < 1e-4f, n << " " << t.node);

    // Death ends lying on the back: the root turned a quarter about X.
    const Track* root = nullptr;
    for (const auto& t : byName("death").tracks)
        if (t.node == "root" && t.channel == Channel::Rotation) root = &t;
    REQUIRE(root);
    const glm::vec4 v = root->keys.back().value;
    CHECK(std::abs(glm::degrees(glm::angle(glm::quat(v.w, v.x, v.y, v.z))) - 90.0f) < 5.0f);

    auto slam = clipAt("bone_warden/slam");
    REQUIRE(slam);
    CHECK(hasEvent(*slam, "hit"));
    CHECK(clipAt("training_dummy/hit"));
}
