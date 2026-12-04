// Editor --dump and --selftest: no window. The self-test makes one asset of each kind through the
// same tool code the Editor's tabs use, saves it, reopens it, and loads it with the runtime
// readers the game uses (docs/TOOLS_EDITOR.md).
#include "EditorApp.h"

#include "bq/core/Log.h"
#include "bq/model/Animation.h"
#include "bq/model/ModelDraw.h"
#include "bq/vfs/LooseFileSource.h"
#include "bq/world/BlockRegistry.h"
#include "bq/worldgen/StampLibrary.h"

#include <glm/gtc/quaternion.hpp>

#include <cstdio>
#include <format>

namespace bq::editor
{

int dumpAsset(const std::string& file)
{
    std::vector<u8> bytes;
    if (!readFileBytes(file, bytes))
    {
        std::fprintf(stderr, "can't read %s\n", file.c_str());
        return 1;
    }
    bool ok = false;
    const std::string text = model::dumpAssetJson(bytes, &ok);
    std::fprintf(ok ? stdout : stderr, "%s\n", text.c_str());
    return ok ? 0 : 1;
}

int importModel(const std::string& in, const std::string& out)
{
    std::vector<u8> bytes;
    if (out.empty())
    {
        std::fprintf(stderr, "usage: Editor --import IN.json --out OUT.bqmodel\n");
        return 1;
    }
    if (!readFileBytes(in, bytes))
    {
        std::fprintf(stderr, "can't read %s\n", in.c_str());
        return 1;
    }
    auto parsed = model::parseModelJson(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    if (!parsed.model)
    {
        std::fprintf(stderr, "%s: %s\n", in.c_str(), parsed.error.c_str());
        return 1;
    }
    if (auto err = writeFileAtomic(out, model::writeModel(*parsed.model)); !err.empty())
    {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    std::printf("%s: %zu nodes, %zu sockets\n", out.c_str(), parsed.model->nodes.size(), parsed.model->sockets.size());
    return 0;
}

namespace
{

struct Checker
{
    int failures = 0;
    void check(bool ok, const std::string& what)
    {
        std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        if (!ok)
        {
            ++failures;
            BQ_LOG_ERROR("selftest", "FAIL {}", what);
        }
    }
};

} // namespace

int runSelfTest(const GameContent& content, const vfs::WorkspacePaths& paths)
{
    Checker c;
    const auto dir = paths.cacheRoot / "editor" / "selftest";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    const BlockRegistry& blocks = content.blockRegistry;
    const auto stone = blocks.find("stone");
    const auto planks = blocks.find("planks").value_or(stone.value_or(1));
    c.check(stone.has_value(), "the block registry has stone");
    const MaterialId s = stone.value_or(1);

    // Stamp: build, save as text layers, reopen through the tool, load with the game's loader.
    {
        StampTool tool(content);
        tool.newDocument();
        tool.doc.newStamp("selftest_hut", {7, 5, 7});
        tool.doc.fillBox({0, 0, 0}, {6, 0, 6}, Voxel::make(s));
        tool.doc.fillBox({0, 1, 0}, {6, 3, 6}, Voxel::make(planks), true);
        tool.doc.fillBox({1, 1, 1}, {5, 3, 5}, Voxel::air());
        tool.doc.setVoxel({3, 4, 3}, Voxel::make(planks, VoxelShape::Ramp, HeightLevel::Full, Orientation::East));
        tool.doc.addMarker({StampMarkerType::LootChest, {3, 1, 3}, "selftest"});
        const auto file = dir / "stamps" / "selftest_hut" / "selftest_hut.stamp.json";
        const auto err = tool.saveFile(file);
        c.check(err.empty(), "stamp saves" + (err.empty() ? "" : ": " + err));
        c.check(!tool.dirty(), "stamp is clean after saving");
        StampTool again(content);
        const auto openErr = again.openFile(file);
        c.check(openErr.empty(), "stamp reopens" + (openErr.empty() ? "" : ": " + openErr));
        c.check(again.doc.state().body.voxels == tool.doc.state().body.voxels, "stamp voxels survive save and reopen");
        vfs::Vfs v;
        v.mount("assets", std::make_unique<vfs::LooseFileSource>(dir));
        StampLibrary lib;
        std::string libErr;
        const bool loaded = lib.load(v, blocks, &libErr);
        c.check(loaded && lib.find("selftest_hut"), "the game's StampLibrary loads the saved stamp" + (libErr.empty() ? "" : ": " + libErr));
        if (const auto* st = lib.find("selftest_hut")) c.check(st->meta.markers.size() == 1, "the stamp's marker survives");

        // A big stamp saves a binary body the library also reads.
        StampTool big(content);
        big.doc.newStamp("selftest_big", {40, 24, 40});
        big.doc.fillBox({0, 0, 0}, {39, 1, 39}, Voxel::make(s));
        const auto bigFile = dir / "stamps" / "selftest_big" / "selftest_big.stamp.json";
        c.check(big.saveFile(bigFile).empty(), "big stamp saves");
        c.check(std::filesystem::exists(bigFile.parent_path() / "selftest_big.bqstamp"), "big stamp writes a .bqstamp body");
        StampLibrary lib2;
        c.check(lib2.load(v, blocks, &libErr) && lib2.find("selftest_big") && lib2.find("selftest_big")->body.voxels == big.doc.state().body.voxels,
            "the game loads the big stamp's body");
        StampTool bigAgain(content);
        c.check(bigAgain.openFile(bigFile).empty() && bigAgain.doc.state().body.voxels == big.doc.state().body.voxels, "big stamp reopens in the Editor");

        // Stamp Builder edits: paint keeps shapes, a region turn is one undo step.
        const size_t undoBefore = again.doc.undoCount();
        const MaterialId cobble = blocks.find("cobblestone").value_or(s);
        c.check(again.doc.paint({0, 4, 0}, {6, 4, 6}, cobble) && again.doc.at({3, 4, 3}).shape() == VoxelShape::Ramp &&
                again.doc.at({3, 4, 3}).material() == cobble,
            "paint changes the block and keeps the ramp");
        c.check(again.doc.transformRegion({0, 0, 0}, {6, 4, 6}, 1) && again.doc.undoCount() == undoBefore + 2 &&
                again.doc.at({3, 4, 3}).orientation() == Orientation::South,
            "turning the whole stamp turns its ramp (east to south) in one step");

        // Terrain preview: the game's generator places the stamp, and its chunks mesh.
        edit::TerrainPreview preview;
        edit::TerrainPreviewOptions opts;
        opts.rotation = 2;
        const auto previewErr = preview.build(again.doc.state(), content.worldgen, blocks, opts);
        c.check(previewErr.empty() && preview.ready() && preview.placement().rotation == 2, "terrain preview finds a spot" + (previewErr.empty() ? "" : ": " + previewErr));
        size_t triangles = 0;
        for (const auto& cc : preview.chunks()) triangles += meshChunk(MeshInput::fromSampler(preview.sampler(), blocks, cc), blocks).indices.size() / 3;
        c.check(triangles > 0, std::format("terrain preview meshes ({} triangles)", triangles));
    }

    // Model: build, save, reopen, read with the runtime reader.
    model::Model savedModel;
    {
        ModelTool tool;
        auto& d = tool.doc;
        const i32 torso = d.addNode(0, model::Primitive::Box, "torso");
        const i32 arm = d.addNode(torso, model::Primitive::Box, "arm_r");
        model::ModelNode n = d.state().nodes[static_cast<size_t>(arm)];
        n.position = {0.35f, 0.4f, 0.0f};
        n.offset = {0.0f, -0.3f, 0.0f};
        n.size = {0.15f, 0.6f, 0.15f};
        d.setNode(arm, n);
        d.addSocket({"hand_r", arm, {0.0f, -0.6f, 0.0f}, glm::quat(1, 0, 0, 0)});
        d.mirror(arm);
        d.setNodeSet({"upper_body", {static_cast<u16>(torso), static_cast<u16>(arm)}});
        const auto file = dir / "models" / "selftest_figure.bqmodel";
        const auto err = tool.saveFile(file);
        c.check(err.empty(), "model saves" + (err.empty() ? "" : ": " + err));
        ModelTool again;
        c.check(again.openFile(file).empty(), "model reopens");
        c.check(again.doc.state().nodes == tool.doc.state().nodes, "model nodes survive save and reopen");
        c.check(again.doc.state().findSocket("hand_l") != nullptr, "mirrored socket is saved");
        std::vector<u8> bytes;
        readFileBytes(file, bytes);
        auto r = model::readModel(bytes);
        c.check(r.model.has_value(), "the runtime reader loads the model" + (r.error.empty() ? "" : ": " + r.error));
        if (r.model) savedModel = *r.model;
        bool ok = false;
        model::dumpAssetJson(bytes, &ok);
        c.check(ok, "the model dumps as JSON");
        if (r.model)
        {
            auto back = model::parseModelJson(model::dumpModelJson(*r.model));
            c.check(back.model && *back.model == *r.model, "the JSON imports back to the same model" + (back.error.empty() ? "" : ": " + back.error));
            // What the viewport draws: one instance per primitive, coloured from the slots.
            std::vector<glm::mat4> mats;
            model::evaluate(*r.model, nullptr, mats);
            model::ModelDrawList list;
            model::appendModel(list, *r.model, mats, glm::mat4(1.0f), r.model->slotColors, nullptr);
            c.check(list.draws.size() == 3, std::format("the model draws its three primitives ({})", list.draws.size()));
            // Clicking the right arm in the viewport selects it.
            const i32 armR = again.doc.state().findNode("arm_r");
            const glm::vec3 armCentre = glm::vec3(mats[static_cast<size_t>(armR)] * glm::vec4(0.0f, -0.3f, 0.0f, 1.0f));
            c.check(again.pickNode(armCentre + glm::vec3(0, 0, -5), {0, 0, 1}) == armR, "picking selects the node under the cursor");
        }
    }

    // Clip: key it on the model, save, reopen, bind to the model and sample it.
    {
        AnimTool tool;
        auto& d = tool.doc;
        d.newClip("wave", 1.0f, true);
        const glm::quat up = glm::angleAxis(glm::radians(-120.0f), glm::vec3(0, 0, 1));
        d.setKey("arm_r", model::Channel::Rotation, 0.0f, {0, 0, 0, 1});
        d.setKey("arm_r", model::Channel::Rotation, 0.5f, {up.x, up.y, up.z, up.w}, model::Ease::EaseInOut);
        d.setKey("arm_r", model::Channel::Rotation, 1.0f, {0, 0, 0, 1});
        d.addEvent({0.5f, "sfx", "wave"});
        const auto file = dir / "animations" / "selftest_figure" / "wave.bqanim";
        const auto err = tool.saveFile(file);
        c.check(err.empty(), "clip saves" + (err.empty() ? "" : ": " + err));
        AnimTool again;
        c.check(again.openFile(file).empty() && again.doc.state() == tool.doc.state(), "clip survives save and reopen");
        std::vector<u8> bytes;
        readFileBytes(file, bytes);
        auto r = model::readClip(bytes);
        c.check(r.clip.has_value(), "the runtime reader loads the clip");
        if (r.clip && !savedModel.nodes.empty())
        {
            const auto b = model::bindClip(*r.clip, savedModel);
            c.check(b.missing.empty(), "the clip binds to the model by node name");
            model::Animator anim;
            anim.setModel(&savedModel);
            anim.play(&*r.clip, 0.0f);
            std::vector<model::Animator::Fired> fired;
            anim.update(0.5f, &fired);
            const i32 armIdx = savedModel.findNode("arm_r");
            const float dot = armIdx >= 0 ? std::abs(glm::dot(anim.pose()[static_cast<size_t>(armIdx)].rotation, up)) : 0.0f;
            c.check(dot > 0.999f, "the Animator plays the saved clip");
            c.check(fired.size() == 1, "the clip's event fires");
        }
    }

    std::filesystem::remove_all(dir, ec);
    std::printf("%s: %d failure(s)\n", c.failures ? "SELFTEST FAILED" : "SELFTEST PASSED", c.failures);
    return c.failures ? 1 : 0;
}

} // namespace bq::editor
