#include <doctest.h>

#include "bq/edit/ModelDocument.h"

#include <glm/gtc/quaternion.hpp>

using namespace bq;
using namespace bq::edit;
using namespace bq::model;

TEST_CASE("Model document: add, rename, edit and delete nodes with undo")
{
    ModelDocument d;
    d.newModel();
    REQUIRE(d.state().nodes.size() == 1);
    const i32 torso = d.addNode(0, Primitive::Box, "torso");
    const i32 arm = d.addNode(torso, Primitive::Box, "arm_r");
    const i32 hand = d.addNode(arm, Primitive::Sphere, "hand_r");
    CHECK(d.addNode(7, Primitive::Box) == -1);
    CHECK(d.addNode(torso, Primitive::Box, "torso") == 4); // a taken name gets a suffix
    CHECK(d.state().nodes[4].name == "torso_2");
    CHECK(d.addSocket({"hand_r", hand, {}, glm::quat(1, 0, 0, 0)}));
    CHECK(!d.addSocket({"hand_r", hand, {}, glm::quat(1, 0, 0, 0)})); // duplicate name
    CHECK(d.setNodeSet({"upper_body", {static_cast<u16>(torso), static_cast<u16>(arm), static_cast<u16>(hand)}}));

    CHECK(!d.rename(arm, "torso")); // taken
    CHECK(d.rename(arm, "upper_arm_r"));

    ModelNode n = d.state().nodes[static_cast<size_t>(arm)];
    n.position = {0.3f, 0.2f, 0.0f};
    n.name = "ignored";
    CHECK(d.setNode(arm, n));
    CHECK(d.state().nodes[static_cast<size_t>(arm)].name == "upper_arm_r");
    CHECK(d.state().nodes[static_cast<size_t>(arm)].position.x == doctest::Approx(0.3f));
    CHECK(!d.setNode(arm, n)); // unchanged

    // Deleting the arm takes the hand, its socket and set entries with it.
    CHECK(d.removeNode(arm));
    CHECK(d.state().nodes.size() == 3);
    CHECK(d.state().findNode("hand_r") == -1);
    CHECK(d.state().sockets.empty());
    CHECK(d.state().findSet("upper_body")->nodes.size() == 1);
    CHECK(validate(d.state()).empty());
    d.undo();
    CHECK(d.state().nodes.size() == 5);
    CHECK(d.state().sockets.size() == 1);
}

TEST_CASE("Model document: re-parenting keeps parent-first order and refuses cycles")
{
    ModelDocument d;
    d.newModel();
    const i32 a = d.addNode(0, Primitive::Box, "a");
    const i32 b = d.addNode(0, Primitive::Box, "b");
    const i32 c = d.addNode(a, Primitive::Box, "c");
    d.addSocket({"tip", c, {}, glm::quat(1, 0, 0, 0)});
    CHECK(!d.reparent(a, c)); // under its own child
    CHECK(!d.reparent(a, a));
    // a goes under b, which comes after it: the order is rebuilt so parents stay first.
    CHECK(d.reparent(a, b));
    CHECK(validate(d.state()).empty());
    const auto& m = d.state();
    CHECK(m.nodes[static_cast<size_t>(m.findNode("a"))].parent == m.findNode("b"));
    CHECK(m.nodes[static_cast<size_t>(m.findNode("c"))].parent == m.findNode("a"));
    CHECK(m.findSocket("tip")->node == m.findNode("c"));
    CHECK(d.reparent(m.findNode("c"), -1)); // to a root
    CHECK(validate(d.state()).empty());
}

TEST_CASE("Model document: re-parenting preserves worldspace transform")
{
    ModelDocument d;
    d.newModel();
    const i32 p1 = d.addNode(0, Primitive::Box, "p1");
    const i32 p2 = d.addNode(0, Primitive::Box, "p2");
    const i32 child = d.addNode(p1, Primitive::Box, "child");
    const i32 grand = d.addNode(child, Primitive::Sphere, "grand");

    ModelNode n1 = d.state().nodes[static_cast<size_t>(p1)];
    n1.position = {1.0f, 2.0f, -0.5f};
    n1.rotation = glm::angleAxis(glm::radians(35.0f), glm::normalize(glm::vec3(0.0f, 1.0f, 0.2f)));
    n1.scale = {1.5f, 1.5f, 1.5f};
    REQUIRE(d.setNode(p1, n1));

    ModelNode n2 = d.state().nodes[static_cast<size_t>(p2)];
    n2.position = {-2.0f, 0.5f, 3.0f};
    n2.rotation = glm::angleAxis(glm::radians(-50.0f), glm::normalize(glm::vec3(1.0f, 0.5f, 0.0f)));
    n2.scale = {0.75f, 0.75f, 0.75f};
    REQUIRE(d.setNode(p2, n2));

    ModelNode nc = d.state().nodes[static_cast<size_t>(child)];
    nc.position = {0.3f, -0.4f, 0.8f};
    nc.rotation = glm::angleAxis(glm::radians(20.0f), glm::normalize(glm::vec3(0.0f, 0.0f, 1.0f)));
    nc.scale = {1.2f, 0.8f, 1.0f};
    REQUIRE(d.setNode(child, nc));

    ModelNode ng = d.state().nodes[static_cast<size_t>(grand)];
    ng.position = {0.0f, 0.5f, 0.0f};
    REQUIRE(d.setNode(grand, ng));

    auto expectMatNear = [](const glm::mat4& a, const glm::mat4& b)
    {
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r) CHECK(a[c][r] == doctest::Approx(b[c][r]).epsilon(1e-4f));
    };

    std::vector<glm::mat4> matsBefore;
    evaluate(d.state(), nullptr, matsBefore);
    const glm::mat4 childWorld = matsBefore[static_cast<size_t>(child)];
    const glm::mat4 grandWorld = matsBefore[static_cast<size_t>(grand)];

    // Reparent child from p1 to p2.
    REQUIRE(d.reparent(child, p2));
    CHECK(validate(d.state()).empty());
    std::vector<glm::mat4> matsAfter;
    evaluate(d.state(), nullptr, matsAfter);
    const i32 child2 = d.state().findNode("child");
    const i32 grand2 = d.state().findNode("grand");
    REQUIRE(child2 >= 0);
    REQUIRE(grand2 >= 0);
    expectMatNear(matsAfter[static_cast<size_t>(child2)], childWorld);
    expectMatNear(matsAfter[static_cast<size_t>(grand2)], grandWorld);

    // Reparent child to root (-1).
    REQUIRE(d.reparent(child2, -1));
    CHECK(validate(d.state()).empty());
    std::vector<glm::mat4> matsRoot;
    evaluate(d.state(), nullptr, matsRoot);
    const i32 child3 = d.state().findNode("child");
    const i32 grand3 = d.state().findNode("grand");
    expectMatNear(matsRoot[static_cast<size_t>(child3)], childWorld);
    expectMatNear(matsRoot[static_cast<size_t>(grand3)], grandWorld);

    // Undo restores both parent and local transform.
    d.undo();
    d.undo();
    CHECK(d.state().nodes[static_cast<size_t>(child)].parent == p1);
    CHECK(d.state().nodes[static_cast<size_t>(child)].position.x == doctest::Approx(nc.position.x));
    CHECK(d.state().nodes[static_cast<size_t>(child)].position.y == doctest::Approx(nc.position.y));
    CHECK(d.state().nodes[static_cast<size_t>(child)].position.z == doctest::Approx(nc.position.z));
}

TEST_CASE("Model document: duplicate and mirror copy a whole subtree")
{
    ModelDocument d;
    d.newModel();
    const i32 arm = d.addNode(0, Primitive::Box, "arm_r");
    const i32 hand = d.addNode(arm, Primitive::Box, "hand_r");
    ModelNode n = d.state().nodes[static_cast<size_t>(arm)];
    n.position = {0.4f, 1.3f, 0.1f};
    n.offset = {0.05f, -0.3f, 0.0f};
    n.rotation = glm::angleAxis(glm::radians(30.0f), glm::normalize(glm::vec3(0, 1, 1)));
    n.faceColor[0] = 0xFF0000FFu;
    d.setNode(arm, n);
    d.addSocket({"hand_r", hand, {0.02f, 0, 0}, glm::quat(1, 0, 0, 0)});

    const i32 copy = d.duplicate(arm);
    REQUIRE(copy == 3);
    CHECK(d.state().nodes[3].name == "arm_r_2");
    CHECK(d.state().nodes[4].parent == 3);

    const i32 left = d.mirror(arm);
    REQUIRE(left == 5);
    const auto& m = d.state();
    CHECK(m.nodes[5].name == "arm_l");
    CHECK(m.nodes[6].name == "hand_l");
    CHECK(m.nodes[6].parent == 5);
    CHECK(m.nodes[5].position.x == doctest::Approx(-0.4f));
    CHECK(m.nodes[5].offset.x == doctest::Approx(-0.05f));
    CHECK(m.nodes[5].faceColor[1] == 0xFF0000FFu); // +x face colour moved to -x
    REQUIRE(m.findSocket("hand_l"));
    CHECK(m.findSocket("hand_l")->node == 6);
    CHECK(m.findSocket("hand_l")->position.x == doctest::Approx(-0.02f));
    // The mirrored arm's world transform is the reflection of the original's.
    std::vector<glm::mat4> mats;
    evaluate(m, nullptr, mats);
    const glm::vec3 r = glm::vec3(primitiveMatrix(m.nodes[static_cast<size_t>(arm)], mats[static_cast<size_t>(arm)]) * glm::vec4(0.5f, 0.5f, 0.5f, 1));
    const glm::vec3 l = glm::vec3(primitiveMatrix(m.nodes[5], mats[5]) * glm::vec4(-0.5f, 0.5f, 0.5f, 1));
    CHECK(l.x == doctest::Approx(-r.x));
    CHECK(l.y == doctest::Approx(r.y));
    CHECK(l.z == doctest::Approx(r.z));
    CHECK(validate(m).empty());
    CHECK(swapSideName("left_eye") == "right_eye");
    CHECK(swapSideName("torso") == "torso");

    // A plane defaults flat (size.y == 0), and mirroring across X flips its texture UV so asymmetric
    // hair/fur cards mirror cleanly.
    const i32 hairL = d.addNode(0, Primitive::Plane, "cheek_fur_l");
    CHECK(d.state().nodes[static_cast<size_t>(hairL)].size.y == doctest::Approx(0.0f));
    const i32 tex = d.addTexture("creatures/wolf_mane");
    ModelNode hn = d.state().nodes[static_cast<size_t>(hairL)];
    hn.position = {-0.2f, 0.8f, -0.3f};
    hn.faceTexture[2] = {static_cast<i16>(tex), 0, {0.0f, 0.0f, 1.0f, 1.0f}};
    d.setNode(hairL, hn);
    const i32 hairR = d.mirror(hairL);
    REQUIRE(hairR >= 0);
    const auto& mr = d.state().nodes[static_cast<size_t>(hairR)];
    CHECK(mr.name == "cheek_fur_r");
    CHECK(mr.position.x == doctest::Approx(0.2f));
    CHECK(mr.faceTexture[2].uv.x == doctest::Approx(1.0f));
    CHECK(mr.faceTexture[2].uv.z == doctest::Approx(-1.0f));
}

TEST_CASE("Model document: saving gives a file the runtime reader loads, with bounds")
{
    ModelDocument d;
    d.newModel();
    const i32 box = d.addNode(0, Primitive::Box, "body");
    ModelNode n = d.state().nodes[static_cast<size_t>(box)];
    n.size = {0.6f, 1.4f, 0.4f};
    n.position = {0, 0.7f, 0};
    d.setNode(box, n);
    const i32 tex = d.addTexture("cloth/tunic");
    CHECK(d.addTexture("cloth/tunic") == tex);
    CHECK(d.setSlotColor(MaterialSlot::Primary, 0x336699FFu));
    CHECK(!d.setSlotColor(MaterialSlot::Fixed, 0));
    const auto bytes = d.save();
    auto r = readModel(bytes);
    REQUIRE_MESSAGE(r.model, r.error);
    CHECK(r.model->boundsMax.y == doctest::Approx(1.4f));
    CHECK(r.model->slotColors[static_cast<size_t>(MaterialSlot::Primary)] == 0x336699FFu);
    ModelDocument reopened;
    CHECK(reopened.open(bytes).empty());
    CHECK(!reopened.dirty());
    CHECK(reopened.state().nodes.size() == 2);
    CHECK(!reopened.open(std::vector<u8>{1, 2, 3}).empty());
}

TEST_CASE("Model document: copy, cut and paste subtrees with sockets and textures")
{
    ModelDocument src;
    src.newModel();
    const i32 torso = src.addNode(0, Primitive::Box, "torso");
    const i32 arm = src.addNode(torso, Primitive::Box, "arm_r");
    const i32 hand = src.addNode(arm, Primitive::Sphere, "hand_r");
    const i32 tex = src.addTexture("cloth/sleeve");
    ModelNode an = src.state().nodes[static_cast<size_t>(arm)];
    an.position = {0.3f, 0.4f, 0.0f};
    an.faceTexture[0] = {static_cast<i16>(tex), 1, {0.0f, 0.0f, 1.0f, 1.0f}};
    src.setNode(arm, an);
    CHECK(src.addSocket({"hand_r", hand, {0.0f, -0.1f, 0.0f}, glm::quat(1, 0, 0, 0)}));

    // Copy and paste into the same model under root: unique names for nodes and sockets, one undo step.
    const ModelClipboard clip = src.copyNodes(arm);
    REQUIRE(clip.nodes.size() == 2);
    REQUIRE(clip.sockets.size() == 1);
    REQUIRE(clip.textures == std::vector<std::string>{"cloth/sleeve"});

    const size_t undoBefore = src.undoCount();
    const i32 pasted = src.pasteNodes(clip, 0);
    REQUIRE(pasted >= 0);
    CHECK(src.undoCount() == undoBefore + 1);
    CHECK(src.state().nodes[static_cast<size_t>(pasted)].name == "arm_r_2");
    CHECK(src.state().nodes[static_cast<size_t>(pasted)].parent == 0);
    CHECK(src.state().nodes[static_cast<size_t>(pasted + 1)].name == "hand_r_2");
    CHECK(src.state().nodes[static_cast<size_t>(pasted + 1)].parent == pasted);
    REQUIRE(src.state().findSocket("hand_r_2") != nullptr);
    CHECK(src.state().findSocket("hand_r_2")->node == pasted + 1);
    CHECK(validate(src.state()).empty());

    // Undo reverts the whole paste in one step.
    src.undo();
    CHECK(src.state().nodes.size() == 4);
    CHECK(src.state().sockets.size() == 1);

    // Paste the same clipboard into a separate model: textures are carried over and remapped.
    ModelDocument dst;
    dst.newModel();
    dst.addTexture("wood/plank"); // offset index 0 so the pasted texture must remap to 1
    const i32 dstArm = dst.pasteNodes(clip, 0);
    REQUIRE(dstArm == 1);
    CHECK(dst.state().nodes[1].name == "arm_r");
    CHECK(dst.state().nodes[2].name == "hand_r");
    CHECK(dst.state().nodes[2].parent == 1);
    CHECK(dst.state().textures.size() == 2);
    CHECK(dst.state().textures[1] == "cloth/sleeve");
    CHECK(dst.state().nodes[1].faceTexture[0].texture == 1);
    REQUIRE(dst.state().findSocket("hand_r") != nullptr);
    CHECK(dst.state().findSocket("hand_r")->node == 2);
    CHECK(validate(dst.state()).empty());
}
