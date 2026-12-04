#include <doctest.h>

#include "bq/edit/AnimDocument.h"

#include <glm/gtc/quaternion.hpp>

using namespace bq;
using namespace bq::edit;
using namespace bq::model;

TEST_CASE("Animation document: keys, moves, easing, copy and paste with undo")
{
    AnimDocument d;
    d.newClip("attack", 1.0f);
    const glm::vec4 up{0, 1, 0, 0};
    CHECK(d.setKey("arm_r", Channel::Position, 0.0f, {0, 0, 0, 0}));
    CHECK(d.setKey("arm_r", Channel::Position, 0.5f, up));
    CHECK(!d.setKey("arm_r", Channel::Position, 0.5f, up)); // same key again
    CHECK(d.setKey("arm_r", Channel::Position, 0.50001f, {0, 2, 0, 0})); // replaces, doesn't add
    REQUIRE(d.state().tracks.size() == 1);
    CHECK(d.state().tracks[0].keys.size() == 2);
    CHECK(d.state().tracks[0].keys[1].value.y == doctest::Approx(2.0f));
    CHECK(d.setKey("arm_r", Channel::Rotation, 0.2f, {0, 0, 0, 2})); // normalised
    CHECK(d.state().tracks[1].keys[0].value.w == doctest::Approx(1.0f));
    CHECK(d.setKey("arm_r", Channel::Position, 9.0f, up)); // clamped to the end
    CHECK(d.state().tracks[0].keys.back().time == doctest::Approx(1.0f));

    // Moving the 0.5 key onto the 1.0 key replaces it.
    const KeyRef mid{0, 1};
    CHECK(d.moveKeys(std::span(&mid, 1), 0.5f));
    CHECK(d.state().tracks[0].keys.size() == 2);
    CHECK(d.state().tracks[0].keys[1].value.y == doctest::Approx(2.0f));
    d.undo();
    CHECK(d.state().tracks[0].keys.size() == 3);

    const KeyRef first{0, 0};
    CHECK(d.setEase(std::span(&first, 1), Ease::Cubic));
    CHECK(!d.setEase(std::span(&first, 1), Ease::Cubic));
    CHECK(d.state().tracks[0].keys[0].ease == Ease::Cubic);

    const std::vector<KeyRef> both{{0, 1}, {0, 2}};
    const KeyClipboard c = d.copyKeys(both);
    REQUIRE(c.keys.size() == 2);
    CHECK(c.keys[0].key.time == doctest::Approx(0.0f));
    CHECK(c.keys[1].key.time == doctest::Approx(0.5f));
    CHECK(d.pasteKeys(c, 0.25f));
    CHECK(d.state().tracks[0].keys.size() == 5); // 0, 0.25, 0.5, 0.75, 1.0

    CHECK(d.deleteKeys(both));
    CHECK(d.state().tracks[0].keys.size() == 3);
    const KeyRef rot{1, 0};
    CHECK(d.deleteKeys(std::span(&rot, 1)));
    CHECK(d.state().tracks.size() == 1); // empty tracks go away
    const KeyRef bad{9, 0};
    CHECK(!d.deleteKeys(std::span(&bad, 1)));
    CHECK(validate(d.state()).empty());
}

TEST_CASE("Animation document: length, loop, events and keying a pose")
{
    AnimDocument d;
    d.newClip("walk", 2.0f, true);
    d.setKey("leg_r", Channel::Position, 1.8f, {0, 0, 1, 0});
    d.setKey("leg_r", Channel::Position, 0.4f, {0, 0, 0, 0});
    CHECK(d.addEvent({1.5f, "footstep", "right"}));
    CHECK(d.addEvent({0.5f, "footstep", "left"}));
    CHECK(d.state().events[0].tag == "left"); // sorted
    CHECK(d.setEvent(0, {1.9f, "footstep", "left"}));
    CHECK(d.state().events[1].tag == "left");
    CHECK(d.setLength(1.0f)); // drops what's past the end
    CHECK(d.state().tracks[0].keys.size() == 1);
    CHECK(d.state().events.empty());
    d.undo();
    CHECK(d.setLength(4.0f, true)); // stretches instead
    CHECK(d.state().tracks[0].keys[1].time == doctest::Approx(3.6f));
    CHECK(d.setLoop(false));
    CHECK(d.rename("walk_slow"));
    CHECK(validate(d.state()).empty());

    // Keying a pose stores values relative to the rest pose.
    Model m;
    ModelNode root;
    root.name = "root";
    m.nodes.push_back(root);
    ModelNode leg;
    leg.name = "leg_l";
    leg.parent = 0;
    leg.position = {-0.1f, 0.8f, 0};
    m.nodes.push_back(leg);
    Pose pose = restPose(m);
    pose[1].position.z = 0.3f;
    pose[1].rotation = glm::angleAxis(glm::radians(20.0f), glm::vec3(1, 0, 0));
    const std::vector<i32> nodes{1};
    CHECK(d.keyPose(m, pose, nodes, 1.0f));
    const i32 pt = d.findTrack("leg_l", Channel::Position);
    REQUIRE(pt >= 0);
    CHECK(d.state().tracks[static_cast<size_t>(pt)].keys[0].value.z == doctest::Approx(0.3f));
    CHECK(d.state().tracks[static_cast<size_t>(pt)].keys[0].value.y == doctest::Approx(0.0f));
    // Sampling the saved clip gives the pose back.
    auto r = readClip(d.save());
    REQUIRE_MESSAGE(r.clip, r.error);
    Pose back;
    samplePose(*r.clip, bindClip(*r.clip, m), m, 1.0f, back);
    CHECK(back[1].position.z == doctest::Approx(0.3f));
    CHECK(glm::dot(back[1].rotation, pose[1].rotation) == doctest::Approx(1.0f));
    const std::vector<i32> none{7};
    CHECK(!d.keyPose(m, pose, none, 0.0f));

    AnimDocument reopened;
    CHECK(reopened.open(d.save()).empty());
    CHECK(reopened.state() == d.state());
}
