// Editor --dump and --selftest: no window. The self-test makes one asset of each kind through the
// same tool code the Editor's tabs use, saves it, reopens it, and loads it with the runtime
// readers the game uses (docs/TOOLS_EDITOR.md).
#include "EditorApp.h"

#include "bq/combat/Factions.h"
#include "bq/script/ScriptHost.h"
#include "bq/core/Log.h"
#include "bq/model/Animation.h"
#include "bq/model/ModelDraw.h"
#include "bq/vfs/LooseFileSource.h"
#include "bq/vfx/VfxDefs.h"
#include "bq/world/BlockRegistry.h"
#include "bq/worldgen/StampLibrary.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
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
        std::fprintf(stderr, "usage: Editor --import IN.json --out OUT.bqmodel|OUT.bqanim\n");
        return 1;
    }
    if (!readFileBytes(in, bytes))
    {
        std::fprintf(stderr, "can't read %s\n", in.c_str());
        return 1;
    }
    const std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    std::vector<u8> binary;
    std::string summary;
    if (out.ends_with(".bqanim"))
    {
        auto parsed = model::parseClipJson(text);
        if (!parsed.clip)
        {
            std::fprintf(stderr, "%s: %s\n", in.c_str(), parsed.error.c_str());
            return 1;
        }
        binary = model::writeClip(*parsed.clip);
        summary = std::format("{} tracks, {} events", parsed.clip->tracks.size(), parsed.clip->events.size());
    }
    else
    {
        auto parsed = model::parseModelJson(text);
        if (!parsed.model)
        {
            std::fprintf(stderr, "%s: %s\n", in.c_str(), parsed.error.c_str());
            return 1;
        }
        binary = model::writeModel(*parsed.model);
        summary = std::format("{} nodes, {} sockets", parsed.model->nodes.size(), parsed.model->sockets.size());
    }
    if (auto err = writeFileAtomic(out, binary); !err.empty())
    {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    std::printf("%s: %s\n", out.c_str(), summary.c_str());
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
        tool.doc.addZone({StampZoneType::Custom, {1, 1, 1}, {5, 3, 5}, "waiting"});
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
        if (const auto* st = lib.find("selftest_hut"))
        {
            c.check(st->meta.markers.size() == 1, "the stamp's marker survives");
            c.check(st->meta.zones.size() == 1 && st->meta.zones[0].tag == "waiting", "the stamp's zone survives");
        }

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
        const i32 hair = d.addNode(torso, model::Primitive::Plane, "mane");
        model::ModelNode hn = d.state().nodes[static_cast<size_t>(hair)];
        hn.position = {0.0f, 0.55f, 0.0f};
        hn.size = {0.4f, 0.0f, 0.4f};
        d.setNode(hair, hn);
        d.addSocket({"hand_r", arm, {0.0f, -0.6f, 0.0f}, glm::quat(1, 0, 0, 0)});
        d.mirror(arm);
        d.setNodeSet({"upper_body", {static_cast<u16>(torso), static_cast<u16>(arm)}});
        const auto file = dir / "models" / "selftest_figure.bqmodel";
        const auto err = tool.saveFile(file);
        c.check(err.empty(), "model saves" + (err.empty() ? "" : ": " + err));
        ModelTool dup;
        const auto dupFile = dir / "models" / "selftest_figure_copy.bqmodel";
        c.check(dup.createFile(dupFile, file).empty() && dup.path == dupFile && !dup.dirty(), "model duplicates into a new open file");
        c.check(dup.doc.addNode(0, model::Primitive::Box, "crest") >= 0 && dup.dirty(), "duplicated model can be edited");
        c.check(dup.saveFile(dupFile).empty(), "duplicated model saves");
        ModelTool again;
        c.check(again.openFile(file).empty(), "model reopens");
        c.check(again.doc.state().findNode("crest") < 0, "editing duplicate leaves original model unchanged");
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
            c.check(list.draws.size() == 4, std::format("the model draws its four primitives ({})", list.draws.size()));
            // Clicking the right arm or the flat plane in the viewport selects it.
            const i32 armR = again.doc.state().findNode("arm_r");
            const glm::vec3 armCentre = glm::vec3(mats[static_cast<size_t>(armR)] * glm::vec4(0.0f, -0.3f, 0.0f, 1.0f));
            c.check(again.pickNode(armCentre + glm::vec3(0, 0, -5), {0, 0, 1}) == armR, "picking selects the node under the cursor");
            const i32 maneIdx = again.doc.state().findNode("mane");
            c.check(again.pickNode({0.0f, 2.0f, 0.0f}, {0, -1, 0}) == maneIdx, "picking selects a flat plane");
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

    // Animation tab: pose a node at the playhead, key it, preview a layer over a base clip.
    if (!savedModel.nodes.empty())
    {
        AnimTool tool;
        tool.setModel(savedModel, "selftest_figure");
        tool.doc.newClip("raise", 1.0f, false);
        const i32 arm = savedModel.findNode("arm_r");
        tool.selected = arm;
        tool.time = 0.5f;
        c.check(tool.keySelected(), "K keys the selected node at the playhead");
        const i32 rotTrack = tool.doc.findTrack("arm_r", model::Channel::Rotation);
        c.check(rotTrack >= 0 && tool.doc.state().tracks[static_cast<size_t>(rotTrack)].keys.size() == 1 &&
                std::abs(tool.doc.state().tracks[static_cast<size_t>(rotTrack)].keys[0].time - 0.5f) < 1e-4f,
            "the key lands at the playhead");
        // Turn the arm 90 degrees at 1 s; the pose halfway between is part of the way there.
        const glm::quat turn = glm::angleAxis(glm::radians(90.0f), glm::vec3(1, 0, 0));
        tool.doc.setKey("arm_r", model::Channel::Rotation, 1.0f, {turn.x, turn.y, turn.z, turn.w});
        model::Pose pose;
        tool.poseAt(0.75f, pose);
        const glm::quat rest = savedModel.nodes[static_cast<size_t>(arm)].rotation;
        const float angle = glm::degrees(glm::angle(glm::inverse(rest) * pose[static_cast<size_t>(arm)].rotation));
        c.check(angle > 30.0f && angle < 60.0f, std::format("the pose between keys is interpolated ({:.1f} degrees)", angle));
        tool.keySel = {{static_cast<size_t>(rotTrack), 1.0f}};
        c.check(tool.selectedRefs().size() == 1, "selected keys resolve by track and time");
        c.check(tool.doc.moveKeys(tool.selectedRefs(), -0.25f), "selected keys move");
        c.check(std::abs(tool.doc.state().tracks[static_cast<size_t>(rotTrack)].keys.back().time - 0.75f) < 1e-4f, "the moved key is at its new time");
    }

    // VFX tab: every shipped effect file opens, loads with the game's reader, plays each effect,
    // and saves back to the same effects; edits undo.
    {
        std::vector<std::filesystem::path> files;
        for (auto it = std::filesystem::directory_iterator(paths.assetsRoot / "vfx", ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec))
            if (it->path().extension() == ".json") files.push_back(it->path());
        c.check(!files.empty(), "assets/vfx has effect files");
        size_t effects = 0;
        std::vector<std::string> silent;
        for (const auto& file : files)
        {
            VfxTool tool;
            const auto err = tool.openFile(file);
            c.check(err.empty() && tool.problems().empty(),
                file.filename().string() + " opens and loads" + (err.empty() ? "" : ": " + err) + (tool.problems().empty() ? "" : ": " + tool.problems().front()));
            for (const auto& id : tool.doc.effectIds())
            {
                tool.peakParticles = 0;
                tool.selectEffect(id);
                tool.simulate(2.5f);
                ++effects;
                if (tool.peakParticles == 0) silent.push_back(id);
            }
            const auto out = dir / "vfx" / file.filename();
            const auto saveErr = tool.saveFile(out);
            c.check(saveErr.empty(), file.filename().string() + " saves" + (saveErr.empty() ? "" : ": " + saveErr));
            VfxTool again;
            c.check(again.openFile(out).empty() && again.doc.state() == tool.doc.state() && again.doc.save() == tool.doc.save(),
                file.filename().string() + " survives save and reopen unchanged");
        }
        c.check(silent.empty(), std::format("all {} effects make particles{}", effects, silent.empty() ? "" : " (silent: " + silent.front() + ")"));

        VfxTool tool;
        tool.newDocument();
        c.check(tool.doc.addEffect("ability.selftest.impact") && !tool.doc.addEffect("ability.selftest.impact"), "an effect is added once");
        const int em = tool.doc.addEmitter("ability.selftest.impact");
        c.check(em == 1 && tool.doc.setEmitterValue("ability.selftest.impact", 1, "blend", "emit"), "an emitter is added and edited");
        vfx::VfxDefs defs;
        std::vector<std::string> errors;
        c.check(tool.doc.validate(defs, errors) && defs.effect("ability.selftest.impact") &&
                defs.effect("ability.selftest.impact")->emitters[1].blend == vfx::Blend::Emit,
            "the edited effect loads with the game's reader");
        tool.doc.undo();
        c.check(!tool.doc.emitter("ability.selftest.impact", 1)->contains("blend"), "undo takes the edit back");
        c.check(tool.doc.renameEffect("ability.selftest.impact", "ability.selftest.area") && tool.doc.effect("ability.selftest.area") &&
                tool.doc.effectIds().size() == 2,
            "an effect renames in place");
        c.check(tool.doc.setEmitterValue("ability.selftest.area", 0, "bogus_key", 1) && !tool.doc.validate(defs, errors), "an unknown key fails validation");
    }

    // Town tab: every shipped town type opens, validates with the game's reader and saves back
    // unchanged; a walled town lays out on real terrain with every required district; edits
    // undo, and a broken definition is refused.
    {
        std::vector<std::filesystem::path> files;
        for (auto it = std::filesystem::directory_iterator(paths.assetsRoot / "data" / "towns" / "types", ec);
            !ec && it != std::filesystem::directory_iterator(); it.increment(ec))
            if (it->path().filename().string().ends_with(".town.json")) files.push_back(it->path());
        std::sort(files.begin(), files.end());
        c.check(!files.empty(), "assets/data/towns/types has town types");
        for (const auto& file : files)
        {
            TownTool tool(content);
            const auto err = tool.openFile(file);
            TownDef def;
            std::vector<std::string> errors;
            const bool valid = err.empty() && tool.doc.validate(content.worldgen.towns, def, errors);
            c.check(valid, file.filename().string() + " opens and validates" + (err.empty() ? "" : ": " + err) + (errors.empty() ? "" : ": " + errors.front()));
            const auto out = dir / "towns" / file.filename();
            const auto saveErr = tool.saveFile(out);
            TownTool again(content);
            c.check(saveErr.empty() && again.openFile(out).empty() && again.doc.state() == tool.doc.state() && again.doc.save() == tool.doc.save(),
                file.filename().string() + " survives save and reopen unchanged" + (saveErr.empty() ? "" : ": " + saveErr));
        }

        // A town part's town fields survive the Stamp Builder, and its terrain preview places it.
        {
            StampTool part(content);
            const auto partErr = part.openFile(paths.assetsRoot / "stamps" / "towns" / "smithy" / "smithy.stamp.json");
            const auto& town = part.doc.state().meta.town;
            c.check(partErr.empty() && town && town->district == "crafting", "a town part opens with its district" + (partErr.empty() ? "" : ": " + partErr));
            const auto out = dir / "parts" / "stamps" / "smithy" / "smithy.stamp.json";
            c.check(part.saveFile(out).empty(), "the town part saves");
            vfs::Vfs v;
            v.mount("assets", std::make_unique<vfs::LooseFileSource>(dir / "parts"));
            StampLibrary lib;
            std::string libErr;
            const CookedStamp* saved = lib.load(v, blocks, &libErr) ? lib.find("smithy") : nullptr;
            c.check(saved && saved->meta.town && town && saved->meta.town->district == town->district && saved->meta.town->tags == town->tags &&
                    saved->meta.town->biomes == town->biomes && saved->meta.town->underground == town->underground,
                "the game loads the saved town part with its town fields" + (libErr.empty() ? "" : ": " + libErr));
            edit::TerrainPreview preview;
            const auto previewErr = preview.build(part.doc.state(), content.worldgen, blocks, {});
            c.check(previewErr.empty() && preview.ready(), "a town part previews on terrain" + (previewErr.empty() ? "" : ": " + previewErr));
        }

        TownTool tool(content);
        c.check(tool.openFile(paths.assetsRoot / "data" / "towns" / "types" / "walled_town.town.json").empty(), "walled_town opens in the Town tab");
        tool.seed = 1337;
        const bool found = tool.findSite();
        c.check(found && tool.plan() && tool.plan()->ok(),
            "a walled town lays out near the origin" +
                (found ? std::format(" ({} parts)", tool.plan()->parts.size()) : ": " + (tool.problems().empty() ? std::string("?") : tool.problems().front())));
        c.check(found && tool.missingDistricts().empty(), "the layout has every required district");
        const int radius = tool.doc.value("radius")->get<int>();
        c.check(tool.doc.set("radius", radius + 8) && tool.doc.value("radius")->get<int>() == radius + 8, "a field edits");
        tool.doc.undo();
        c.check(tool.doc.value("radius")->get<int>() == radius, "undo takes the edit back");
        tool.doc.set("script", "no_such_script");
        TownDef def;
        std::vector<std::string> errors;
        c.check(!tool.doc.validate(content.worldgen.towns, def, errors) && !tool.saveFile(dir / "towns" / "broken.town.json").empty(),
            "a town type with a missing script is refused");
    }

    // Quests tab: every shipped quest file opens with no problems and saves back to the same
    // quests; edits undo; a bad reference and a duplicate id are refused, and a rename follows
    // through "requires".
    {
        const auto files = listFiles(paths.assetsRoot / "data" / "quests", ".json");
        c.check(!files.empty(), "assets/data/quests has quest files");
        for (const auto& file : files)
        {
            QuestTool tool(content, paths);
            const auto err = tool.openFile(file);
            const auto& p = tool.problems();
            c.check(err.empty() && p.empty() && !tool.doc.questIds().empty(),
                file.filename().string() + " opens with no problems" + (err.empty() ? "" : ": " + err) + (p.empty() ? "" : ": " + p.front()));
            const auto out = dir / "quests" / file.filename();
            const auto saveErr = tool.saveFile(out);
            c.check(saveErr.empty(), file.filename().string() + " saves" + (saveErr.empty() ? "" : ": " + saveErr));
            QuestTool again(content, paths);
            c.check(again.openFile(out).empty() && again.doc.state() == tool.doc.state(), file.filename().string() + " survives save and reopen");
            QuestDatabase db;
            std::vector<std::string> errors;
            std::vector<u8> bytes;
            readFileBytes(out, bytes);
            db.parse(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), "saved", errors);
            // The game loads every quest file together, so a quest may require one from another file.
            const auto others = tool.otherQuests();
            for (const auto& q : others) db.add(q);
            db.validate(&content.items, &content.combat, &content.blockRegistry, errors);
            c.check(errors.empty() && db.quests().size() == tool.doc.questIds().size() + others.size(),
                file.filename().string() + " as saved loads with the game's reader" + (errors.empty() ? "" : ": " + errors.front()));
        }

        QuestTool tool(content, paths);
        c.check(tool.sourceIds(QuestSourceKind::Npc).size() > 0 && tool.sourceIds(QuestSourceKind::Creature).size() > 0 &&
                tool.sourceIds(QuestSourceKind::Block).size() > 0 && tool.sourceIds(QuestSourceKind::Item).size() > 0,
            "each kind of giver has things to pick");
        c.check(tool.problems().empty(), "a new quest file loads as it is");
        c.check(tool.doc.addQuest("selftest_scroll") && !tool.doc.addQuest("selftest_scroll"), "a quest is added once");
        c.check(tool.doc.set("selftest_scroll", "giver", edit::QuestJson{{"item", "weathered_letter"}}) &&
                tool.doc.set("selftest_scroll", "objectives", edit::QuestJson::array({edit::QuestJson{{"use", "bone_pile"}}})) &&
                tool.doc.set("selftest_scroll", "requires", edit::QuestJson::array({"new_quest"})),
            "a quest's giver, objectives and requires are edited");
        QuestDatabase db;
        std::vector<std::string> errors;
        c.check(tool.doc.validate(tool.otherQuests(), &content.items, &content.combat, &content.blockRegistry, errors, &db) && db.find("selftest_scroll") &&
                db.find("selftest_scroll")->giver.is(QuestSourceKind::Item, "weathered_letter") &&
                db.find("selftest_scroll")->objectives.front().kind == ObjectiveKind::Use,
            "the edited quest loads with the game's reader" + (errors.empty() ? "" : ": " + errors.front()));
        c.check(tool.doc.renameQuest("new_quest", "selftest_first") && tool.doc.quest("selftest_scroll")->at("requires")[0] == "selftest_first",
            "renaming a quest renames it where others require it");
        tool.doc.undo();
        c.check(tool.doc.quest("new_quest") && !tool.doc.quest("selftest_first"), "undo takes the rename back");
        tool.doc.set("selftest_scroll", "giver", edit::QuestJson{{"npc", "wolf"}});
        c.check(!tool.problems().empty() && !tool.saveFile(dir / "quests" / "broken.json").empty(), "an npc giver that is a mob is refused");
        tool.doc.undo();
        {
            const auto places = tool.objectiveIds(ObjectiveKind::Visit);
            auto has = [&](const char* id)
            { return std::find(places.begin(), places.end(), id) != places.end(); };
            c.check(has("crypt_entrance") && has("ranch_cows") && has("walled_town") && !has("crypt_hall"),
                "visit offers POIs, town parts and towns, not dungeon rooms");
            tool.doc.set("selftest_scroll", "objectives",
                edit::QuestJson::array({edit::QuestJson{{"visit", "crypt_entrance"}}, edit::QuestJson{{"script", "ring_bells"}, {"count", 3}}}));
            c.check(tool.problems().empty(), "visit and script objectives load" + (tool.problems().empty() ? "" : ": " + tool.problems().front()));
            {
                tool.doc.set("selftest_scroll", "objectives",
                    edit::QuestJson::array({edit::QuestJson{{"kill", "wolf"}, {"party", false}}, edit::QuestJson{{"script", "ring_bells"}, {"party", true}}}));
                QuestDatabase partyDb;
                std::vector<std::string> partyErrors;
                const QuestDef* pq = tool.doc.validate(tool.otherQuests(), &content.items, &content.combat, &content.blockRegistry, partyErrors, &partyDb) ? partyDb.find("selftest_scroll") : nullptr;
                c.check(pq && !pq->objectives[0].party && pq->objectives[1].party, "an objective's party setting overrides its kind's default");
                tool.doc.undo();
            }
            tool.doc.set("selftest_scroll", "objectives", edit::QuestJson::array({edit::QuestJson{{"visit", "atlantis"}}}));
            c.check(!tool.problems().empty(), "a visit to an unknown place is refused");
            tool.doc.undo();
            tool.doc.undo();
        }
        {
            tool.doc.set("selftest_scroll", "rewards",
                edit::QuestJson{{"gear", edit::QuestJson::array({edit::QuestJson{{"gear", "sword"}, {"parts", {{"hilt", "hilt:oak"}, {"blade", "blade:steel"}}}, {"affixes", {"glowing"}}, {"upgrade", 2}}})}});
            QuestDatabase gearDb;
            std::vector<std::string> gearErrors;
            const bool ok = tool.doc.validate(tool.otherQuests(), &content.items, &content.combat, &content.blockRegistry, gearErrors, &gearDb) &&
                gearDb.find("selftest_scroll") && rewardText(gearDb.find("selftest_scroll")->reward, content.items) == "Glowing Steel Sword +2";
            c.check(ok, "a gear reward loads and is named as the bag names it" + (gearErrors.empty() ? "" : ": " + gearErrors.front()));
            tool.doc.set("selftest_scroll", "rewards",
                edit::QuestJson{{"gear", edit::QuestJson::array({edit::QuestJson{{"gear", "sword"}, {"parts", {{"hilt", "hilt:oak"}, {"blade", "blade:oak"}}}}})}});
            c.check(!tool.problems().empty(), "a gear reward with a wooden blade is refused");
            tool.doc.undo();
            tool.doc.undo();
        }
        c.check(tool.problems().empty(), "undo makes it load again");
        c.check(tool.doc.addQuest("wolves_at_the_gate") && !tool.problems().empty(), "an id another quest file has is refused");
    }

    // Stage 11 quest fields in the Quests tab: standing, time limit, bounty, reputation and a
    // choice of rewards load with the game's reader; unknown factions and tiers are refused; chains
    // save and follow renames; renaming a quest a dialogue or rumor names is a problem.
    {
        QuestTool tool(content, paths);
        const auto starter = paths.assetsRoot / "data" / "quests" / "starter.json";
        c.check(tool.openFile(starter).empty() && tool.problems().empty() && tool.doc.chains().size() >= 2,
            "starter.json opens with its chains" + (tool.problems().empty() ? "" : ": " + tool.problems().front()));
        const std::string id = "wolves_at_the_gate";
        tool.doc.set(id, "requires_standing", edit::QuestJson{{"faction", "townsfolk"}, {"tier", "friendly"}});
        tool.doc.set(id, "time_limit_seconds", 900);
        edit::QuestJson rewards = tool.doc.quest(id)->at("rewards");
        rewards["reputation"] = edit::QuestJson{{"townsfolk", 150}, {"temple", -25}};
        rewards["choose_one"] = edit::QuestJson::array({edit::QuestJson{{"item", "minor_healing_potion"}, {"count", 2}},
            edit::QuestJson{{"gear", "sword"}, {"parts", {{"hilt", "hilt:oak"}, {"blade", "blade:steel"}}}}});
        tool.doc.set(id, "rewards", rewards);
        QuestDatabase db;
        std::vector<std::string> errors;
        const bool ok = tool.doc.validate(tool.otherQuests(), &content.items, &content.combat, &content.blockRegistry, errors, &db, &content.stamps,
            &content.worldgen.towns, &content.factions);
        const QuestDef* q = ok ? db.find(id) : nullptr;
        c.check(q && q->requiresFaction == "townsfolk" && q->requiresTier == "friendly" && q->timeLimit == 900 && q->reward.reputation.size() == 2 &&
                q->reward.chooseOne.size() == 2 && q->reward.chooseOne[1].gear.size() == 1 && tool.problems().empty(),
            "standing, time limit, reputation and choose_one load with the game's reader" + (errors.empty() ? "" : ": " + errors.front()));
        const auto saved = dir / "quests" / "stage11.json";
        c.check(tool.saveFile(saved).empty(), "the quest file with the new fields saves");
        {
            QuestTool again(content, paths);
            c.check(again.openFile(saved).empty() && again.doc.state() == tool.doc.state(), "the new fields and chains survive save and reopen");
        }
        tool.doc.set(id, "requires_standing", edit::QuestJson{{"faction", "wild_beasts"}, {"tier", "friendly"}});
        c.check(!tool.problems().empty(), "a standing with a faction that has no reputation is refused");
        tool.doc.undo();
        tool.doc.set(id, "requires_standing", edit::QuestJson{{"faction", "townsfolk"}, {"tier", "beloved"}});
        c.check(!tool.problems().empty(), "an unknown standing tier is refused");
        tool.doc.undo();
        rewards["reputation"] = edit::QuestJson{{"no_such_faction", 50}};
        tool.doc.set(id, "rewards", rewards);
        c.check(!tool.problems().empty(), "a reputation reward for an unknown faction is refused");
        tool.doc.undo();
        tool.doc.set(id, "turn_in", edit::QuestJson());
        c.check(!tool.problems().empty(), "choose_one without a turn-in is refused");
        tool.doc.undo();
        c.check(tool.problems().empty(), "undo makes it load again");

        // Bounty contracts: given by a block, no prerequisites.
        tool.doc.set("the_guilds_errand", "bounty", true);
        c.check(!tool.problems().empty(), "a bounty contract given by an npc is refused");
        tool.doc.undo();

        // Chains: a rename follows into the chain; a chapter that doesn't require the one before is refused.
        c.check(tool.doc.renameQuest("into_the_crypt", "selftest_crypt"), "a chained quest renames");
        bool inChain = false;
        for (const auto& ch : tool.doc.chains())
            for (const auto& x : ch["quests"]) inChain |= x == "selftest_crypt";
        c.check(inChain, "renaming a quest renames it in the file's chains");
        tool.doc.undo();
        edit::QuestJson chains = tool.doc.chains();
        chains.push_back(edit::QuestJson{{"id", "selftest_chain"}, {"name", "Self-test"}, {"quests", {"the_guilds_errand", "the_bandits_orders"}}});
        c.check(tool.doc.setChains(chains) && !tool.problems().empty(), "a chain whose chapters don't require each other is refused");
        tool.doc.undo();
        c.check(!tool.doc.setChains(tool.doc.chains()), "setting the same chains changes nothing");

        // Dialogue and rumors name quests: renaming one they name is a problem.
        c.check(tool.doc.renameQuest("the_guilds_errand", "selftest_errand") && !tool.problems().empty() &&
                tool.problems().front().starts_with("dialogue or rumors:"),
            "renaming a quest a dialogue offers is a problem" + (tool.problems().empty() ? "" : ": " + tool.problems().front()));
        tool.doc.undo();
        c.check(tool.doc.renameQuest("the_bandits_orders", "selftest_orders") && !tool.problems().empty(), "renaming a quest a rumor leads to is a problem");
        tool.doc.undo();
        c.check(tool.problems().empty(), "undo makes it load again");
    }

    // Dialogue and factions: the game's dialogue trees and rumors check out against what it loaded
    // (npcs, quests, factions, items); every faction a creature, vendor or quest names exists; a
    // creature that talks is an npc in one dialogue at most.
    {
        std::vector<std::string> errors;
        content.dialogue.validate(&content.combat, &content.quests, &content.factions, &content.items, errors);
        c.check(errors.empty() && !content.dialogue.empty(), std::format("the game's {} dialogue tree(s) check out{}", content.dialogue.dialogues().size(), errors.empty() ? "" : ": " + errors.front()));
        errors.clear();
        content.rumors.validate(&content.combat, &content.quests, &content.factions, &content.items, errors);
        c.check(errors.empty() && !content.rumors.empty(), std::format("the game's {} rumor(s) check out{}", content.rumors.rumors().size(), errors.empty() ? "" : ": " + errors.front()));
        errors.clear();
        content.quests.validateFactions(content.factions, errors);
        c.check(errors.empty(), "every faction and tier the quests name exists" + (errors.empty() ? "" : ": " + errors.front()));
        std::string badCreature;
        for (const auto& cr : content.combat.creatures())
            if ((!cr.faction.empty() && !content.factions.find(cr.faction)) || (!cr.org.empty() && !content.factions.find(cr.org)))
                badCreature = cr.id;
        c.check(badCreature.empty() && !content.factions.empty(), "every creature's faction and org exists" + (badCreature.empty() ? "" : ": " + badCreature));
        std::string talker;
        for (const auto& d : content.dialogue.dialogues())
            for (const auto& npc : d.npcs)
                if (const CreatureDef* cr = content.combat.creature(npc); !cr || !cr->npc || content.dialogue.forNpc(npc) != &d) talker = npc;
        c.check(talker.empty(), "each creature that talks is an npc with one dialogue" + (talker.empty() ? "" : ": " + talker));
        // The matrix is symmetric, and players have a standing only with factions that keep one.
        bool symmetric = true;
        const size_t nf = content.factions.factions().size();
        for (size_t a = 1; a <= nf; ++a)
            for (size_t b = 1; b <= nf; ++b)
                symmetric &= content.factions.enemies(static_cast<FactionDatabase::Index>(a), static_cast<FactionDatabase::Index>(b)) ==
                    content.factions.enemies(static_cast<FactionDatabase::Index>(b), static_cast<FactionDatabase::Index>(a));
        c.check(symmetric, "faction enmity is symmetric");
        c.check(!content.factions.tracked().empty() && content.factions.tiers().size() >= 2 && content.factions.tierIndex("friendly") >= 0,
            "factions have standings and tiers");
    }

    // Stage 12 (docs/SOCIAL.md): the mailbox and vault blocks, the company hall part with its clerk
    // and vault, the clerk's and guildmaster's dialogue, the rank table, the world guilds and the
    // Community windows.
    {
        c.check(blocks.find("mailbox").has_value() && blocks.find("company_vault").has_value(), "the mailbox and company_vault blocks exist");
        const CookedStamp* mailbox = content.stamps.find("mailbox");
        c.check(mailbox && mailbox->meta.isTownPart(), "the mailbox town part exists");
        const CookedStamp* hall = content.stamps.find("company_hall");
        bool clerkPost = false, vault = false;
        if (hall)
        {
            for (const auto& m : hall->meta.markers) clerkPost |= m.type == StampMarkerType::NpcAnchor && m.tag == "hall_clerk";
            const auto vaultId = blocks.find("company_vault");
            for (const auto& v : hall->body.voxels) vault |= vaultId && v.material() == *vaultId;
        }
        c.check(hall && hall->meta.isTownPart() && clerkPost && vault, "the company_hall part has a hall_clerk post and a company_vault");
        const CreatureDef* clerk = content.combat.creature("hall_clerk");
        auto offers = [&](std::string_view creature, DialogueActionKind kind)
        {
            const DialogueDef* d = content.dialogue.forNpc(creature);
            if (!d) return false;
            for (const auto& n : d->nodes)
                for (const auto& ch : n.choices)
                    for (const auto& a : ch.actions)
                        if (a.kind == kind) return true;
            return false;
        };
        c.check(clerk && clerk->npc && offers("hall_clerk", DialogueActionKind::Hall), "the hall_clerk is an npc whose dialogue offers the ledger");
        const DialogueDef* gm = content.dialogue.forNpc("guildmaster_npc");
        c.check(offers("guildmaster_npc", DialogueActionKind::Charter) && gm && gm->node("guilds"),
            "the guildmaster charters companies and talks about the world guilds");
        const auto& cfg = content.config.companies;
        const auto& leader = cfg.ranks[0];
        c.check(leader.invite && leader.kick && leader.promote && leader.motd && leader.notes && leader.hall && leader.withdrawGold < 0 && leader.withdrawItems < 0,
            "the company Leader can do everything, with no vault limit");
        c.check(cfg.vaultTabs >= 1 && cfg.vaultTabs <= 4 && cfg.maxMembers >= 2, "the company settings are in range");
        std::string emptyGuild;
        for (const FactionDef* g : content.factions.guilds())
        {
            bool staffed = false;
            for (const auto& cr : content.combat.creatures()) staffed |= cr.org == g->id;
            bool halls = true;
            for (const auto& h : g->guild->halls) halls &= content.stamps.find(h) != nullptr;
            if (!staffed || !halls) emptyGuild = g->id;
        }
        c.check(content.factions.guilds().size() >= 4 && emptyGuild.empty(), "every world guild has people and its halls are stamps" + (emptyGuild.empty() ? "" : ": " + emptyGuild));
        std::string missing;
        for (const char* screen : {"social", "mail", "company", "company_charter", "company_invite", "company_hall", "vault"})
            if (!std::filesystem::exists(paths.assetsRoot / "ui" / "screens" / (std::string(screen) + ".json"))) missing = screen;
        c.check(missing.empty(), "the Community windows' screens exist" + (missing.empty() ? "" : ": " + missing));
    }

    // New files (the Files panel's New button): each tab makes a blank file named after the new
    // name, and a copy of an existing one, without touching the original.
    {
        const auto made = [&](EditorTool& tool, const std::filesystem::path& file, const std::filesystem::path& from, const char* what)
        {
            const auto err = tool.createFile(file, from);
            c.check(err.empty() && std::filesystem::exists(file) && tool.path == file && !tool.dirty(),
                std::format("New {} {}", what, err.empty() ? file.filename().string() : err));
            return err.empty();
        };
        StampTool stamp(content);
        const auto stampFile = dir / "new" / "stamps" / "ruin" / "ruin.stamp.json";
        if (made(stamp, stampFile, {}, "stamp")) c.check(stamp.doc.state().meta.id == "ruin", "a new stamp takes the file's name as its id");
        const auto stampCopy = dir / "new" / "stamps" / "ruin2" / "ruin2.stamp.json";
        if (made(stamp, stampCopy, stampFile, "stamp copy"))
        {
            StampTool orig(content);
            c.check(orig.openFile(stampFile).empty() && orig.doc.state().meta.id == "ruin" && stamp.doc.state().meta.id == "ruin2",
                "copying a stamp renames the copy and leaves the original");
        }
        c.check(!stamp.createFile(stampFile, {}).empty(), "New refuses a file that exists");
        c.check(stamp.newFilePath(paths, "camp") == paths.assetsRoot / "stamps" / "camp" / "camp.stamp.json", "a new stamp gets its own folder");
        c.check(validNewName("towns/gate_2") && !validNewName("") && !validNewName("a b") && !validNewName("../x") && !validNewName("x/"),
            "new-file names are checked");

        ModelTool model;
        made(model, dir / "new" / "models" / "crate.bqmodel", {}, "model");

        AnimTool anim;
        const auto animFile = dir / "new" / "animations" / "humanoid" / "wave.bqanim";
        if (made(anim, animFile, {}, "animation")) c.check(anim.doc.state().name == "wave", "a new clip is named after its file");
        if (made(anim, dir / "new" / "animations" / "humanoid" / "wave_big.bqanim", animFile, "animation copy"))
            c.check(anim.doc.state().name == "wave_big", "a copied clip takes the new name");

        VfxTool vfx;
        if (made(vfx, dir / "new" / "vfx" / "sparkles.json", {}, "effects file"))
            c.check(vfx.doc.effect("vfx.sparkles") && vfx.selected() == "vfx.sparkles", "a new effects file's effect is vfx.<name>");
        c.check(vfx.newTemplates(paths).empty(), "effects files are never copied (effect ids are global)");

        QuestTool quest(content, paths);
        if (made(quest, dir / "new" / "quests" / "cellar_rats.json", {}, "quest file"))
            c.check(quest.doc.questIds() == std::vector<std::string>{"cellar_rats"} && quest.selected() == "cellar_rats" &&
                    quest.doc.quest("cellar_rats")->at("name") == "Cellar Rats",
                "a new quest file's quest takes the file's name");
        c.check(quest.newTemplates(paths).empty(), "quest files are never copied (quest ids are global)");

        TownTool town(content);
        if (made(town, dir / "new" / "towns" / "river_town.town.json", paths.assetsRoot / "data" / "towns" / "types" / "walled_town.town.json", "town type copy"))
            c.check(town.doc.id() == "river_town" && town.doc.value("name") && *town.doc.value("name") == "River Town", "a copied town type takes the new id and name");

        TableTool table(content, paths);
        if (made(table, dir / "new" / "data" / "spawns" / "forest_pack.json", {}, "table file"))
            c.check(table.activeArrayKey() == "spawn_tables" && table.doc.rowLabel("spawn_tables", 0) == "forest_pack" &&
                    table.problems().empty(),
                "a new table file creates a valid spawn table named after the file");
        {
            TableTool shipped(content, paths);
            const auto err = shipped.openFile(paths.assetsRoot / "data" / "spawns" / "spawns.json");
            c.check(err.empty() && shipped.activeArrayKey() == "spawn_tables" && shipped.doc.rowCount("spawn_tables") > 0 &&
                    shipped.problems().empty(),
                "shipped spawns.json opens cleanly in the Tables tab");
        }

        // The UI tab adds a screen to the open UI (a copy of assets/ui here) and writes only it.
        vfs::AssetSystem uiAssets;
        uiAssets.paths = paths;
        uiAssets.paths.assetsRoot = dir / "new" / "uiroot";
        std::filesystem::create_directories(uiAssets.paths.assetsRoot, ec);
        std::filesystem::copy(paths.assetsRoot / "ui", uiAssets.paths.assetsRoot / "ui", std::filesystem::copy_options::recursive, ec);
        UiTool ui(uiAssets);
        const auto screens = uiAssets.paths.assetsRoot / "ui" / "screens";
        const auto blank = ui.newFilePath(uiAssets.paths, "selftest_blank");
        const auto blankErr = ui.createFile(blank, {});
        c.check(blankErr.empty() && std::filesystem::exists(blank) && ui.doc.screen("selftest_blank") && ui.changedFilesCount() == 0,
            "New screen writes screens/selftest_blank.json" + (blankErr.empty() ? "" : ": " + blankErr));
        const auto copy = ui.newFilePath(uiAssets.paths, "selftest_vendor");
        const auto copyErr = ui.createFile(copy, screens / "vendor.json");
        const auto* copied = ui.doc.screen("selftest_vendor");
        const auto* orig = ui.doc.screen("vendor");
        c.check(copyErr.empty() && copied && orig && (*copied)["name"] == "selftest_vendor" && (*copied)["root"]["id"] == "selftest_vendor" &&
                (*copied)["root"]["children"] == (*orig)["root"]["children"],
            "a copied screen keeps the original's nodes under its own name" + (copyErr.empty() ? "" : ": " + copyErr));
        c.check(!ui.createFile(copy, {}).empty(), "a screen name that exists is refused");
    }

    // Stage 13 milestone 12, the Market and Vendors tabs: the shipped basket and vendors open with
    // no problems and survive save and reopen; edits undo; bad data is refused.
    {
        MarketTool market(content);
        const auto basket = paths.assetsRoot / "data" / "market" / "npc_market.json";
        const auto err = market.openFile(basket);
        c.check(err.empty() && market.problems().empty() && market.doc.size() == content.npcMarket.basket.size(),
            "npc_market.json opens with no problems" + (err.empty() ? "" : ": " + err) + (market.problems().empty() ? "" : ": " + market.problems().front()));
        const auto out = dir / "market" / "npc_market.json";
        const auto saveErr = market.saveFile(out);
        MarketTool again(content);
        c.check(saveErr.empty() && again.openFile(out).empty() && again.doc.state() == market.doc.state(), "the basket survives save and reopen" + saveErr);
        c.check(!market.doc.add("coal", "", 20, 200), "an item already in the basket is refused");
        c.check(market.doc.add("hilt", "pine", 1, 4) && market.problems().empty(), "a part of another material is added");
        c.check(market.doc.set(0, "lot", 5000) && !market.problems().empty() && !market.saveFile(dir / "market" / "bad.json").empty(), "a lot over 1000 is refused");
        market.doc.undo();
        c.check(market.problems().empty(), "undo takes the bad lot back");
        c.check(market.doc.set(0, "item", "no_such_item") && !market.problems().empty(), "an unknown item is refused");
        market.doc.undo();
        c.check(!market.itemOptions().empty(), "the basket has items to pick");

        vfs::AssetSystem vendorAssets;
        c.check(vfs::initAssetSystem(vendorAssets, CommandLine{}), "the Vendors tab reads the assets");
        VendorTool vendors(content, vendorAssets);
        const auto file = paths.assetsRoot / "data" / "vendors" / "vendors.json";
        const auto verr = vendors.openFile(file);
        c.check(verr.empty() && vendors.problems().empty() && vendors.doc.vendorIds().size() == content.items.vendors().size(),
            "vendors.json opens with no problems" + (verr.empty() ? "" : ": " + verr) + (vendors.problems().empty() ? "" : ": " + vendors.problems().front()));
        const auto vout = dir / "vendors" / "vendors.json";
        const auto vsave = vendors.saveFile(vout);
        VendorTool vagain(content, vendorAssets);
        c.check(vsave.empty() && vagain.openFile(vout).empty() && vagain.doc.state() == vendors.doc.state(), "the vendors survive save and reopen" + vsave);
        ItemDatabase saved;
        std::vector<std::string> errors;
        std::vector<u8> bytes;
        readFileBytes(vout, bytes);
        saved.parse(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), "saved", errors);
        bool same = errors.empty() && saved.vendors().size() == content.items.vendors().size();
        for (size_t i = 0; same && i < saved.vendors().size(); ++i)
        {
            const auto& a = saved.vendors()[i];
            const auto* b = content.items.vendor(a.id);
            same = b && a.sells.size() == b->sells.size() && a.prefers == b->prefers && a.buys == b->buys && a.sellRate == b->sellRate && a.markup == b->markup;
        }
        c.check(same, "the vendors as saved read back the same with the game's reader" + (errors.empty() ? "" : ": " + errors.front()));
        const auto kinds = edit::tradeKindOptions(content.items);
        c.check(std::find(kinds.begin(), kinds.end(), "weapon") != kinds.end() && std::find(kinds.begin(), kinds.end(), "potion") != kinds.end(),
            "prefers offers gear kinds and item tags");
        c.check(vendors.doc.set("outpost_trader", "prefers", edit::TradeJson::array({"metal", "potion"})) && vendors.problems().empty(), "a vendor gains prefers");
        c.check(vendors.doc.set("outpost_trader", "prefers", edit::TradeJson::array({"dragons"})) && !vendors.problems().empty() &&
                !vendors.saveFile(dir / "vendors" / "bad.json").empty(),
            "an unknown prefers kind is refused");
        vendors.doc.undo();
        vendors.doc.undo();
        c.check(vendors.problems().empty() && vendors.doc.state() == vagain.doc.state(), "undo takes the prefers back");
        c.check(vendors.doc.set("outpost_trader", "creature", "wolf") && !vendors.problems().empty(), "a vendor whose creature isn't an npc is refused");
    }

    // Stage 14 milestone 11, the Classes tab: the shipped classes, talents and sets open with no
    // problems and survive save and reopen, reading back the same with the game's readers; bad
    // edits are refused and undo; every keystone and set bonus script loads with its hooks.
    {
        vfs::AssetSystem classAssets;
        c.check(vfs::initAssetSystem(classAssets, CommandLine{}), "the Classes tab reads the assets");
        const std::filesystem::path classDir = dir / "classes";
        for (const char* rel : {"data/classes/classes.json", "data/classes/talents.json", "data/items/sets.json"})
        {
            ClassesTool tool(content, classAssets);
            const auto err = tool.openFile(paths.assetsRoot / rel);
            c.check(err.empty() && tool.problems().empty(), std::string(rel) + " opens in the Classes tab with no problems" + (err.empty() ? "" : ": " + err) + (tool.problems().empty() ? "" : ": " + tool.problems().front()));
            const auto out = classDir / std::filesystem::path(rel).filename();
            const auto saveErr = tool.saveFile(out);
            ClassesTool again(content, classAssets);
            c.check(saveErr.empty() && again.openFile(out).empty() && again.doc.state() == tool.doc.state(), std::string(rel) + " survives save and reopen" + saveErr);
        }
        {
            // The saved classes and talents read back the same with the game's reader.
            std::vector<std::string> errors;
            CombatDatabase saved;
            for (const char* f : {"classes.json", "talents.json"})
            {
                std::vector<u8> bytes;
                readFileBytes(classDir / f, bytes);
                saved.parse(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), f, errors);
            }
            bool same = errors.empty() && saved.classes().size() == content.combat.classes().size() && saved.kits().size() == content.combat.kits().size() &&
                saved.talentTrees().size() == content.combat.talentTrees().size() && saved.progression().levelCap == content.combat.progression().levelCap;
            for (size_t i = 0; same && i < saved.talentTrees().size(); ++i)
            {
                const auto& a = saved.talentTrees()[i];
                const auto& b = content.combat.talentTrees()[i];
                same = a.cls == b.cls && a.branches.size() == b.branches.size();
                for (size_t j = 0; same && j < a.branches.size(); ++j)
                {
                    same = a.branches[j].talents.size() == b.branches[j].talents.size();
                    for (size_t k = 0; same && k < a.branches[j].talents.size(); ++k)
                    {
                        const auto& x = a.branches[j].talents[k];
                        const auto& y = b.branches[j].talents[k];
                        same = x.id == y.id && x.row == y.row && x.ranks == y.ranks && x.stats == y.stats && x.script == y.script && x.grants == y.grants && x.power == y.power;
                    }
                }
            }
            c.check(same, "the classes and talents as saved read back the same with the game's reader" + (errors.empty() ? "" : ": " + errors.front()));
            ItemDatabase items;
            std::vector<u8> bytes;
            readFileBytes(classDir / "sets.json", bytes);
            items.parse(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), "sets.json", errors);
            bool setsSame = errors.empty() && items.sets().size() == content.items.sets().size();
            for (size_t i = 0; setsSame && i < items.sets().size(); ++i)
            {
                const auto& a = items.sets()[i];
                const auto& b = content.items.sets()[i];
                setsSame = a.id == b.id && a.affix == b.affix && a.seal == b.seal && a.bonuses.size() == b.bonuses.size();
                for (size_t k = 0; setsSame && k < a.bonuses.size(); ++k)
                    setsSame = a.bonuses[k].pieces == b.bonuses[k].pieces && a.bonuses[k].flat == b.bonuses[k].flat && a.bonuses[k].percent == b.bonuses[k].percent &&
                        a.bonuses[k].script == b.bonuses[k].script;
            }
            c.check(setsSame, "the sets as saved read back the same with the game's reader" + (errors.empty() ? "" : ": " + errors.front()));
        }

        ClassesTool talents(content, classAssets);
        talents.openFile(paths.assetsRoot / "data" / "classes" / "talents.json");
        const auto untouched = talents.doc.state();
        c.check(talents.doc.scripts().size() == 4, "talents.json names four keystone scripts");
        c.check(talents.doc.talentPlace("might_unbound") == std::pair<std::string, std::string>{"fighter_might", "brawn"}, "a talent knows its tree and branch");
        c.check(talents.doc.set(edit::ClassSection::Talents, "might_unbound", "row", 9) && !talents.problems().empty() &&
                !talents.saveFile(classDir / "bad.json").empty(),
            "a talent on row 9 is refused");
        talents.doc.undo();
        c.check(talents.problems().empty(), "undo takes the row back");
        c.check(talents.doc.set(edit::ClassSection::Talents, "might_unbound", "script", "assets:/scripts/talents/no_such.lua") && !talents.problems().empty() &&
                talents.problems().back().find("not found") != std::string::npos,
            "a keystone script that isn't there is refused");
        talents.doc.undo();
        c.check(talents.doc.set(edit::ClassSection::Talents, "might_unbound", "script", "scripts/talents/unbound.lua") && !talents.problems().empty(),
            "a keystone script outside assets:/scripts/ is refused");
        talents.doc.undo();
        c.check(talents.doc.addTalent("fighter_might", "brawn", "selftest_talent", 1) && talents.problems().empty() &&
                talents.doc.talentPlace("selftest_talent").second == "brawn",
            "a new talent goes into its branch");
        c.check(!talents.doc.addTalent("fighter_might", "brawn", "might_unbound", 1), "a talent id that exists is refused");
        c.check(talents.doc.set(edit::ClassSection::Talents, "selftest_talent", "ability", "no_such_ability") && !talents.problems().empty(),
            "a talent naming an unknown ability is refused");
        c.check(talents.doc.remove(edit::ClassSection::Talents, "selftest_talent") && talents.problems().empty(), "a talent is removed");
        while (talents.doc.canUndo()) talents.doc.undo();
        c.check(talents.doc.state() == untouched, "undo takes every edit back");

        ClassesTool sets(content, classAssets);
        sets.openFile(paths.assetsRoot / "data" / "items" / "sets.json");
        c.check(sets.section == edit::ClassSection::Sets && sets.doc.ids(edit::ClassSection::Sets).size() == 4 && sets.doc.scripts().size() == 2,
            "sets.json opens on its four sets, two with bonus scripts");
        c.check(sets.doc.set(edit::ClassSection::Sets, "vigilant", "bonuses", edit::ClassJson::parse(R"({"two": {"flat": {"armor": 1}}})")) && !sets.problems().empty(),
            "a set bonus that isn't a piece count is refused");
        sets.doc.undo();
        c.check(sets.doc.set(edit::ClassSection::Sets, "vigilant", "affix", "swift") && !sets.problems().empty(), "a set whose affix has a rune is refused");
        sets.doc.undo();
        c.check(sets.problems().empty(), "undo takes the set back");

        ClassesTool classes(content, classAssets);
        classes.openFile(paths.assetsRoot / "data" / "classes" / "classes.json");
        c.check(classes.doc.has(edit::ClassSection::Classes) && classes.doc.has(edit::ClassSection::Kits) && classes.doc.entry(edit::ClassSection::Kits, "paladin_core"),
            "classes.json has its classes and kits");
        c.check(classes.doc.set(edit::ClassSection::Classes, "fighter", "tier", 7) && !classes.problems().empty(), "a class of tier 7 is refused");
        classes.doc.undo();
        c.check(!classes.doc.set(edit::ClassSection::Classes, "fighter", "id", "mage"), "renaming a class to an id it shares is refused");
        c.check(classes.doc.add(edit::ClassSection::Classes, "selftest_class") && !classes.doc.add(edit::ClassSection::Classes, "selftest_class"),
            "a class is added once");

        // Every keystone and set bonus script loads, with what it hooks.
        script::ScriptHost host(classAssets.vfs);
        int keystones = 0;
        for (const auto& t : content.combat.talentTrees())
            for (const auto& b : t.branches)
                for (const auto& d : b.talents)
                    if (!d.script.empty())
                    {
                        ++keystones;
                        const bool ok = host.loadScript(d.script) && host.hasHook(d.script, "tooltip") &&
                            (host.hasHook(d.script, "modifyStats") || host.hasHook(d.script, "onDamageDealt") || host.hasHook(d.script, "onDamageTaken"));
                        c.check(ok, "keystone " + d.id + " loads " + d.script + " with its hooks");
                    }
        c.check(keystones == 4, "four keystones ship");
        int bonusScripts = 0;
        for (const auto& set : content.items.sets())
            for (const auto& b : set.bonuses)
                if (!b.script.empty())
                {
                    ++bonusScripts;
                    const bool ok = host.loadScript(b.script) && host.hasHook(b.script, "tooltip") &&
                        (host.hasHook(b.script, "modifyStats") || host.hasHook(b.script, "onDamageDealt"));
                    c.check(ok, "set " + set.id + " bonus loads " + b.script + " with its hooks");
                }
        c.check(bonusScripts == 2, "two set bonus scripts ship");
    }

    // Stage 15 milestone 12: the Achievements tab, and the Tables tab's dungeon and rare checks. The
    // shipped files open with no problems and survive save and reopen; bad edits are refused and undo.
    {
        vfs::AssetSystem achAssets;
        c.check(vfs::initAssetSystem(achAssets, CommandLine{}), "the Achievements tab reads the assets");
        AchievementTool ach(content, achAssets);
        const auto file = paths.assetsRoot / "data" / "achievements" / "achievements.json";
        const auto err = ach.openFile(file);
        c.check(err.empty() && ach.problems().empty() && ach.doc.ids().size() == content.achievements.all().size() &&
                ach.doc.categories().size() == content.achievements.categories().size() && !ach.selected.empty(),
            "achievements.json opens with no problems on its first category" + (err.empty() ? "" : ": " + err) + (ach.problems().empty() ? "" : ": " + ach.problems().front()));
        const auto out = dir / "achievements" / "achievements.json";
        const auto saveErr = ach.saveFile(out);
        AchievementTool again(content, achAssets);
        c.check(saveErr.empty() && again.openFile(out).empty() && again.doc.state() == ach.doc.state(), "the achievements survive save and reopen" + saveErr);
        {
            std::vector<u8> bytes;
            readFileBytes(out, bytes);
            AchievementDatabase saved;
            std::string perr;
            const bool parsed = saved.parse(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), "saved", &perr);
            bool same = parsed && saved.all().size() == content.achievements.all().size();
            for (size_t i = 0; same && i < saved.all().size(); ++i)
            {
                const auto& a = saved.all()[i];
                const auto* b = content.achievements.find(a.id);
                same = b && a.kind == b->kind && a.of == b->of && a.n == b->n && a.points == b->points && a.title == b->title && a.category == b->category;
            }
            c.check(same, "the achievements as saved read back the same with the game's reader" + (perr.empty() ? "" : ": " + perr));
        }
        const auto untouched = ach.doc.state();
        c.check(ach.doc.add("selftest_ach", "combat") && ach.problems().empty() && !ach.doc.add("selftest_ach", "combat"), "an achievement is added once");
        c.check(ach.doc.set("selftest_ach", "of", "no_such_beast") && !ach.problems().empty() && !ach.saveFile(dir / "achievements" / "bad.json").empty(),
            "a kill of an unknown creature is refused");
        ach.doc.undo();
        c.check(ach.doc.set("selftest_ach", "of", edit::AchJson::array({"greyjaw", "rare"})) && ach.problems().empty(), "a kill of a named rare is fine");
        c.check(ach.doc.set("selftest_ach", "title", "Dragonslayer") && !ach.problems().empty(), "a title another achievement gives is refused");
        ach.doc.undo();
        c.check(ach.doc.set("selftest_ach", "kind", "level") && !ach.problems().empty(), "a level achievement naming something is refused");
        c.check(ach.doc.set("selftest_ach", "of", edit::AchJson()) && ach.doc.set("selftest_ach", "n", 99) && !ach.problems().empty(), "a level above the cap is refused");
        c.check(ach.doc.set("selftest_ach", "kind", "script") && ach.problems().empty(), "a script achievement");
        c.check(!ach.doc.set("selftest_ach", "id", "kill_1"), "renaming to an id that's taken is refused");
        c.check(ach.doc.duplicate("rare_10", "selftest_copy") && !ach.doc.entry("selftest_copy")->contains("title") && ach.problems().empty(),
            "a duplicate drops the title (titles are unique)");
        c.check(!ach.doc.removeCategory("combat") && ach.doc.addCategory("selftest_cat", "Self-test") && ach.doc.removeCategory("selftest_cat"),
            "only an empty category is removed");
        c.check(!edit::achievementOfOptions(content, "kill").empty() && !edit::achievementOfOptions(content, "fish").empty() &&
                edit::achievementOfOptions(content, "level").empty(),
            "what `of` can name is offered per kind");
        while (ach.doc.canUndo()) ach.doc.undo();
        c.check(ach.doc.state() == untouched, "undo takes every edit back");

        TableTool dungeons(content, paths);
        dungeons.setVfs(&achAssets.vfs);
        const auto derr = dungeons.openFile(paths.assetsRoot / "data" / "dungeons" / "stronghold.json");
        c.check(derr.empty() && dungeons.problems().empty() && dungeons.encounters().size() == 1 && dungeons.encounters().front().find("Bandit") != std::string::npos,
            "stronghold.json opens with no problems and its dungeon in Encounters" + (dungeons.problems().empty() ? "" : ": " + dungeons.problems().front()));
        const std::string key = dungeons.doc.primaryArrayKey();
        c.check(dungeons.doc.setRowField(key, 0, "boss", "wolf") && !dungeons.problems().empty(), "a dungeon whose boss is no boss is refused");
        dungeons.doc.undo();
        c.check(dungeons.problems().empty(), "undo takes the boss back");

        TableTool creatures(content, paths);
        creatures.setVfs(&achAssets.vfs);
        const auto cerr = creatures.openFile(paths.assetsRoot / "data" / "creatures" / "creatures.json");
        size_t rares = 0, bosses = 0;
        for (const auto& e : creatures.encounters()) rares += e.starts_with("Rare ") ? 1 : 0, bosses += e.starts_with("World boss ") ? 1 : 0;
        size_t wantRares = 0, wantBosses = 0;
        for (const auto& cr : content.combat.creatures()) wantRares += cr.rare ? 1 : 0, wantBosses += cr.worldBoss ? 1 : 0;
        c.check(cerr.empty() && creatures.problems().empty() && rares == wantRares && bosses == wantBosses && rares >= 8 && bosses >= 2,
            "creatures.json lists every rare and world boss in Encounters with no problems" + (creatures.problems().empty() ? "" : ": " + creatures.problems().front()));
        const int greyjaw = creatures.doc.findRowById("creatures", "greyjaw");
        auto rare = greyjaw >= 0 ? *creatures.doc.row("creatures", static_cast<size_t>(greyjaw)) : edit::TableJson();
        if (rare.contains("rare")) rare["rare"]["biomes"] = edit::TableJson::array({"no_such_biome"});
        c.check(greyjaw >= 0 && creatures.doc.setRow("creatures", static_cast<size_t>(greyjaw), rare) && !creatures.problems().empty(), "a rare in an unknown biome is refused");
        creatures.doc.undo();
        c.check(creatures.problems().empty(), "undo takes the biome back");
    }

    std::filesystem::remove_all(dir, ec);
    std::printf("%s: %d failure(s)\n", c.failures ? "SELFTEST FAILED" : "SELFTEST PASSED", c.failures);
    return c.failures ? 1 : 0;
}

} // namespace bq::editor
