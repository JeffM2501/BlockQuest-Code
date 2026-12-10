#include "GltfImport.h"

#include "AnimTool.h"

#include "bq/model/ModelDraw.h"

#include <SDL3/SDL_dialog.h>
#include <glm/gtc/quaternion.hpp>
#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <format>
#include <fstream>
#include <sstream>

namespace bq::editor
{

namespace
{

constexpr u64 kPreviewMerge = 0x67'6C'74'66'70'72'65'76ull; // "gltfprev": live updates make one undo step

std::string readText(const std::filesystem::path& f)
{
    std::ifstream in(f, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

int depthOf(const model::GltfAsset& a, size_t b)
{
    int d = 0;
    for (i32 p = a.bones[b].parent; p >= 0; p = a.bones[static_cast<size_t>(p)].parent) ++d;
    return d;
}

const char* kReference[] = {"Bind pose (skin)", "Rest (node transforms)", "First frame of an animation"};
const char* kFacing[] = {"+Z (glTF default)", "-Z", "+X", "-X"};

} // namespace

std::filesystem::path retargetSettingsFile(const vfs::WorkspacePaths& paths, const std::filesystem::path& source, std::string_view modelId)
{
    return paths.cacheRoot / "editor" / "retarget" / (source.stem().string() + "__" + std::string(modelId) + ".json");
}

// ---- background jobs ---------------------------------------------------------------------------

GltfImporter::~GltfImporter()
{
    if (m_job) m_job->cancel = true;
    if (m_thread.joinable()) m_thread.join();
}

void GltfImporter::start(Job::Kind kind, std::function<void(Job&)> work)
{
    if (m_thread.joinable()) m_thread.join(); // only called with no job running: returns at once
    auto job = std::make_shared<Job>();
    job->kind = kind;
    job->report("Starting", 0.0f);
    m_job = job;
    m_thread = std::thread([job, work = std::move(work)]
    {
        work(*job);
        job->done = true;
    });
}

void GltfImporter::mapOnto(Job& job, const model::Model& m, const std::filesystem::path& settingsFile)
{
    const model::GltfAsset& a = *job.asset;
    job.report("Mapping bones", 0.05f);
    auto& s = job.settings;
    s = {};
    s.map = model::autoMapBones(a, m);
    s.offset.assign(m.nodes.size(), glm::vec3(0.0f));
    model::chooseReference(a, s);
    if (!settingsFile.empty() && std::filesystem::exists(settingsFile)) model::parseRetargetSettings(readText(settingsFile), a, m, s);
    // Which clips loop: a quick, coarse retarget of each (the first and last poses are exact).
    model::RetargetSettings quick = s;
    quick.fps = std::min(s.fps, 10.0f);
    job.entries.clear();
    const size_t n = a.animations.size();
    for (size_t i = 0; i < n; ++i)
    {
        if (job.cancel) return;
        Entry e;
        e.name = model::clipNameFor(a, i);
        e.pick = static_cast<i32>(i) != s.referenceAnimation;
        const float lo = 0.1f + 0.9f * static_cast<float>(i) / static_cast<float>(n), span = 0.9f / static_cast<float>(n);
        job.report(std::format("Checking {} ({}/{})", e.name, i + 1, n), lo);
        model::Clip c = model::retargetAnimation(a, a.animations[i], m, quick, nullptr, [&](float f)
        {
            job.progress = lo + span * f;
            return !job.cancel.load();
        });
        c.name = e.name;
        e.loop = model::looksLooping(c);
        job.entries.push_back(std::move(e));
    }
}

void GltfImporter::startLoad(const std::filesystem::path& file, const AnimTool& tool, const vfs::WorkspacePaths* paths)
{
    std::snprintf(m_pathBuf, sizeof(m_pathBuf), "%s", file.generic_string().c_str());
    m_error.clear();
    m_previewQueued = m_importQueued = false;
    const std::filesystem::path settings = paths ? retargetSettingsFile(*paths, file, tool.modelId()) : std::filesystem::path();
    start(Job::Kind::Load, [file, settings, m = tool.previewModel(), id = tool.modelId()](Job& job)
    {
        job.file = file;
        job.modelId = id;
        job.report("Reading " + file.filename().string(), -1.0f);
        auto r = model::readGltfFile(file);
        if (!r.asset)
        {
            job.error = r.error;
            return;
        }
        job.asset = std::make_shared<const model::GltfAsset>(std::move(*r.asset));
        mapOnto(job, m, settings);
    });
}

void GltfImporter::startRemap(const AnimTool& tool, const vfs::WorkspacePaths* paths)
{
    m_previewQueued = m_importQueued = false;
    const std::filesystem::path settings = paths ? retargetSettingsFile(*paths, m_file, tool.modelId()) : std::filesystem::path();
    start(Job::Kind::Remap, [asset = m_asset, file = m_file, settings, m = tool.previewModel(), id = tool.modelId()](Job& job)
    {
        job.file = file;
        job.modelId = id;
        job.asset = asset;
        mapOnto(job, m, settings);
    });
}

void GltfImporter::startPreview(const AnimTool& tool, size_t anim)
{
    m_previewAnim = static_cast<i32>(anim);
    m_previewQueued = false;
    const Entry e = m_entries[anim];
    start(Job::Kind::Preview, [asset = m_asset, s = m_settings, m = tool.previewModel(), anim, e](Job& job)
    {
        job.anim = static_cast<i32>(anim);
        job.report("Previewing " + e.name, 0.0f);
        job.clip = model::retargetAnimation(*asset, asset->animations[anim], m, s, &job.notes, [&](float f)
        {
            job.progress = f;
            return !job.cancel.load();
        });
        job.clip.name = e.name;
        job.clip.loop = e.loop;
    });
}

void GltfImporter::startImport(EditorContext& ctx, const AnimTool& tool)
{
    m_importQueued = false;
    const auto dir = tool.assetsRoot() / "animations" / tool.modelId();
    const std::filesystem::path settingsFile = ctx.assets ? retargetSettingsFile(ctx.assets->paths, m_file, tool.modelId()) : std::filesystem::path();
    start(Job::Kind::Import, [asset = m_asset, s = m_settings, m = tool.previewModel(), entries = m_entries, dir, settingsFile, overwrite = m_overwrite](Job& job)
    {
        if (!settingsFile.empty()) writeFileAtomic(settingsFile, model::retargetSettingsJson(s, *asset, m));
        size_t total = 0, done = 0, written = 0, skipped = 0;
        for (const auto& e : entries) total += e.pick && !e.name.empty();
        std::string firstError;
        for (size_t a = 0; a < entries.size() && !job.cancel; ++a)
        {
            const Entry& e = entries[a];
            if (!e.pick || e.name.empty()) continue;
            const float lo = static_cast<float>(done) / static_cast<float>(total), span = 1.0f / static_cast<float>(total);
            ++done;
            job.report(std::format("Importing {} ({}/{})", e.name, done, total), lo);
            const auto file = dir / (e.name + ".bqanim");
            if (std::filesystem::exists(file) && !overwrite)
            {
                ++skipped;
                continue;
            }
            model::Clip c = model::retargetAnimation(*asset, asset->animations[a], m, s, nullptr, [&](float f)
            {
                job.progress = lo + span * f;
                return !job.cancel.load();
            });
            if (job.cancel) break;
            c.name = e.name;
            c.loop = e.loop;
            std::string err = model::validate(c);
            if (err.empty()) err = writeFileAtomic(file, model::writeClip(c));
            if (err.empty()) ++written;
            else if (firstError.empty()) firstError = e.name + ": " + err;
        }
        job.status = std::format("Imported {} clip(s) into {}{}{}{}", written, dir.generic_string(), skipped ? std::format(", skipped {} that exist", skipped) : "",
            firstError.empty() ? "" : "; failed " + firstError, job.cancel ? " (cancelled)" : "");
    });
}

void GltfImporter::poll(EditorContext& ctx, AnimTool& tool)
{
    if (!m_job || !m_job->done) return;
    m_thread.join();
    const std::shared_ptr<Job> job = std::move(m_job);
    switch (job->kind)
    {
        case Job::Kind::Load:
        case Job::Kind::Remap:
            if (!job->error.empty())
            {
                m_error = job->error;
                break;
            }
            if (job->cancel) break; // keep what was there
            m_asset = job->asset;
            m_file = job->file;
            m_mappedFor = job->modelId;
            m_settings = std::move(job->settings);
            m_entries = std::move(job->entries);
            m_lastSettings = model::retargetSettingsJson(m_settings, *m_asset, tool.previewModel());
            m_existsAt = -1.0;
            if (job->kind == Job::Kind::Load)
            {
                m_previewAnim = -1;
                m_notes.clear();
            }
            else if (m_previewAnim >= static_cast<i32>(m_entries.size())) m_previewAnim = -1;
            for (size_t a = 0; a < m_entries.size(); ++a)
                if (!pendingAnim.empty() && m_entries[a].name == pendingAnim) m_previewAnim = static_cast<i32>(a), m_previewQueued = true;
            pendingAnim.clear();
            if (job->kind == Job::Kind::Remap && m_live && m_previewAnim >= 0) m_previewQueued = true;
            break;
        case Job::Kind::Preview:
            // Stale (settings changed or another clip was picked since): the queued one follows.
            if (job->cancel || job->anim != m_previewAnim || !m_asset) break;
            m_notes = std::move(job->notes);
            // One undo step for the whole preview session; the document becomes an unsaved clip
            // that Save puts in animations/<model>/<name>.bqanim.
            tool.doc.replace(std::move(job->clip), kPreviewMerge);
            tool.path.clear();
            tool.time = std::min(tool.time, tool.doc.state().length);
            break;
        case Job::Kind::Import:
            m_existsAt = -1.0;
            if (ctx.status) ctx.status(job->status);
            break;
    }
}

// ---- window ------------------------------------------------------------------------------------

void GltfImporter::drawProgress()
{
    if (!m_job) return;
    std::string stage;
    {
        std::lock_guard lock(m_job->mutex);
        stage = m_job->stage;
    }
    const float p = m_job->progress;
    // Below 0: the length isn't known yet (reading the file), which ImGui animates.
    ImGui::ProgressBar(p < 0.0f ? -static_cast<float>(ImGui::GetTime()) : p, ImVec2(-80.0f, 0.0f), stage.c_str());
    ImGui::SameLine();
    ImGui::BeginDisabled(m_job->cancel);
    if (ImGui::Button("Cancel")) m_job->cancel = true;
    ImGui::EndDisabled();
}

void GltfImporter::draw(EditorContext& ctx, AnimTool& tool)
{
    const vfs::WorkspacePaths* paths = ctx.assets ? &ctx.assets->paths : nullptr;
    poll(ctx, tool);
    if (!pendingFile.empty() && !tool.previewModel().nodes.empty() && !m_job)
    {
        open = true;
        startLoad(std::exchange(pendingFile, {}), tool, paths);
    }
    if (!open) return;
    ImGui::SetNextWindowSize(ImVec2(520, 640), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Import glTF animations", &open))
    {
        ImGui::End();
        return;
    }

    const bool loading = m_job && (m_job->kind == Job::Kind::Load || m_job->kind == Job::Kind::Remap);
    const bool importing = m_job && m_job->kind == Job::Kind::Import;
    {
        std::lock_guard lock(m_dialogMutex);
        if (!m_dialogResult.empty() && !m_job) startLoad(std::exchange(m_dialogResult, {}), tool, paths);
    }
    ImGui::BeginDisabled(loading || importing);
    ImGui::SetNextItemWidth(-150.0f);
    const bool enter = ImGui::InputText("##file", m_pathBuf, sizeof(m_pathBuf), ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if ((ImGui::Button("Load") || enter) && !m_job) startLoad(m_pathBuf, tool, paths);
    ImGui::SameLine();
    if (ImGui::Button("Browse..."))
    {
        static const SDL_DialogFileFilter kFilters[] = {{"glTF", "glb;gltf"}};
        m_dialogFolder = m_file.empty() ? std::string() : m_file.parent_path().string();
        SDL_ShowOpenFileDialog(
            [](void* self, const char* const* files, int)
            {
                if (!files || !files[0]) return;
                auto* me = static_cast<GltfImporter*>(self);
                std::lock_guard lock(me->m_dialogMutex);
                me->m_dialogResult = files[0];
            },
            this, nullptr, kFilters, 1, m_dialogFolder.empty() ? nullptr : m_dialogFolder.c_str(), false);
    }
    ImGui::EndDisabled();
    drawProgress();
    if (!m_error.empty()) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", m_error.c_str());
    if (!m_asset)
    {
        if (!loading)
            ImGui::TextWrapped("A .glb (or .gltf) with a skeleton and animations, as Blender, Mixamo and most tools export them. "
                               "Its bones are mapped onto %s's nodes; a model with fewer nodes than bones is fine.",
                tool.modelId().empty() ? "the model" : tool.modelId().c_str());
        ImGui::End();
        return;
    }
    if (!m_job && (m_mappedFor != tool.modelId() || m_settings.map.size() != tool.previewModel().nodes.size()))
    {
        startRemap(tool, paths);
        ImGui::End();
        return;
    }

    size_t joints = 0;
    for (const auto& b : m_asset->bones) joints += b.joint;
    ImGui::Text("%zu nodes (%zu skin joints), %zu animations -> %s", m_asset->bones.size(), joints, m_asset->animations.size(), tool.modelId().c_str());

    // The map and options stay editable while a preview runs (the next one follows the edit),
    // not while the file is mapped again or clips are written.
    ImGui::BeginDisabled(loading || importing);
    if (m_settings.map.size() == tool.previewModel().nodes.size())
    {
        if (ImGui::CollapsingHeader("Bones", ImGuiTreeNodeFlags_DefaultOpen)) drawBones(tool);
        if (ImGui::CollapsingHeader("Retargeting", ImGuiTreeNodeFlags_DefaultOpen)) drawOptions();
        if (ImGui::CollapsingHeader("Animations", ImGuiTreeNodeFlags_DefaultOpen)) drawAnimations(tool);
    }
    ImGui::EndDisabled();

    // Settings changed: refresh the preview, and remember them for this file and model.
    if (!loading && m_settings.map.size() == tool.previewModel().nodes.size())
    {
        const std::string now = model::retargetSettingsJson(m_settings, *m_asset, tool.previewModel());
        if (now != m_lastSettings)
        {
            m_lastSettings = now;
            if (m_live && m_previewAnim >= 0) m_previewQueued = true;
            if (paths && !ImGui::IsAnyItemActive()) writeFileAtomic(retargetSettingsFile(*paths, m_file, tool.modelId()), now);
        }
    }
    // A newer preview makes the running one stale: stop it, the queued one starts next frame.
    if (m_previewQueued && m_job && m_job->kind == Job::Kind::Preview) m_job->cancel = true;
    if (!m_job && m_importQueued) startImport(ctx, tool);
    else if (!m_job && m_previewQueued && m_previewAnim >= 0 && m_previewAnim < static_cast<i32>(m_entries.size()))
        startPreview(tool, static_cast<size_t>(m_previewAnim));
    ImGui::End();
}

void GltfImporter::drawBones(AnimTool& tool)
{
    const auto& m = tool.previewModel();
    if (ImGui::Button("Auto map")) m_settings.map = model::autoMapBones(*m_asset, m);
    ImGui::SameLine();
    if (ImGui::Button("Clear map")) std::fill(m_settings.map.begin(), m_settings.map.end(), -1);
    ImGui::SameLine();
    if (ImGui::Button("Zero turns")) std::fill(m_settings.offset.begin(), m_settings.offset.end(), glm::vec3(0.0f));
    ImGui::SameLine();
    ImGui::Checkbox("Show skeleton", &m_showSkeleton);
    ImGui::TextDisabled("Each node follows one bone; bones between mapped ones fold into them. Unmapped nodes keep\n"
                        "their rest pose on their parent. Turn: an extra local rotation (degrees) to fix a limb.");
    if (!ImGui::BeginTable("bonemap", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY, ImVec2(0, 260)))
        return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Node", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableSetupColumn("Bone", ImGuiTableColumnFlags_WidthStretch, 1.3f);
    ImGui::TableSetupColumn("Turn", ImGuiTableColumnFlags_WidthStretch, 1.2f);
    ImGui::TableHeadersRow();
    for (size_t n = 0; n < m.nodes.size(); ++n)
    {
        ImGui::PushID(static_cast<int>(n));
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        int depth = 0;
        for (i32 p = m.nodes[n].parent; p >= 0; p = m.nodes[static_cast<size_t>(p)].parent) ++depth;
        ImGui::Indent(depth * 8.0f + 1.0f);
        if (ImGui::Selectable(m.nodes[n].name.c_str(), tool.selected == static_cast<i32>(n))) tool.selected = static_cast<i32>(n);
        ImGui::Unindent(depth * 8.0f + 1.0f);

        ImGui::TableNextColumn();
        i32& b = m_settings.map[n];
        ImGui::SetNextItemWidth(-1.0f);
        const char* label = b >= 0 ? m_asset->bones[static_cast<size_t>(b)].name.c_str() : "-";
        if (ImGui::BeginCombo("##bone", label, ImGuiComboFlags_HeightLarge))
        {
            if (ImGui::Selectable("- (rest pose)", b < 0)) b = -1;
            for (size_t k = 0; k < m_asset->bones.size(); ++k)
            {
                const auto& bone = m_asset->bones[k];
                const std::string text = std::string(static_cast<size_t>(depthOf(*m_asset, k)) * 2, ' ') + bone.name;
                const bool dim = !m_asset->isBone(k);
                if (dim) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                if (ImGui::Selectable(text.c_str(), b == static_cast<i32>(k))) b = static_cast<i32>(k);
                if (dim) ImGui::PopStyleColor();
            }
            ImGui::EndCombo();
        }
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::DragFloat3("##turn", &m_settings.offset[n].x, 0.5f, -180.0f, 180.0f, "%.0f");
        ImGui::PopID();
    }
    ImGui::EndTable();
}

void GltfImporter::drawOptions()
{
    auto& s = m_settings;
    int ref = static_cast<int>(s.reference);
    if (ImGui::Combo("Reference pose", &ref, kReference, 3)) s.reference = static_cast<model::RetargetReference>(ref);
    if (s.reference == model::RetargetReference::Animation)
    {
        const char* cur = s.referenceAnimation >= 0 ? m_asset->animations[static_cast<size_t>(s.referenceAnimation)].name.c_str() : "(pick one)";
        if (ImGui::BeginCombo("Reference animation", cur))
        {
            for (size_t a = 0; a < m_asset->animations.size(); ++a)
                if (ImGui::Selectable(m_asset->animations[a].name.c_str(), s.referenceAnimation == static_cast<i32>(a))) s.referenceAnimation = static_cast<i32>(a);
            ImGui::EndCombo();
        }
    }
    ImGui::TextDisabled("Motion is measured from this pose. Without a bind pose, Rest is the same thing.");
    int face = s.sourceFacing;
    if (ImGui::Combo("Source faces", &face, kFacing, 4)) s.sourceFacing = static_cast<u8>(face);
    ImGui::Checkbox("Point limbs like their bones", &s.alignBones);
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("A source in T-pose on a model whose arms hang: each arm and leg node turns to point where its bone points.\n"
                          "Off: nodes only add the bones' motion to their own rest pose (for a source posed like the model).");
    ImGui::Checkbox("Root motion", &s.rootMotion);
    if (s.rootMotion)
    {
        ImGui::SameLine();
        ImGui::Checkbox("in place (up and down only)", &s.inPlace);
        ImGui::DragFloat("Motion scale", &s.rootScale, 0.005f, 0.0f, 100.0f, s.rootScale <= 0.0f ? "auto" : "%.3f");
    }
    ImGui::SliderFloat("Keys per second", &s.fps, 5.0f, 60.0f, "%.0f");
    ImGui::DragFloat("Drop keys within (deg)", &s.rotationTolerance, 0.05f, 0.0f, 5.0f, "%.2f");
}

void GltfImporter::drawAnimations(AnimTool& tool)
{
    ImGui::Checkbox("Live preview", &m_live);
    ImGui::SameLine();
    ImGui::TextDisabled("Preview puts the clip in the editor, unsaved; Save writes it.");
    // Which clips are already on disk: looked up twice a second, not every frame.
    if (m_exists.size() != m_entries.size() || ImGui::GetTime() - m_existsAt > 0.5)
    {
        m_existsAt = ImGui::GetTime();
        m_exists.resize(m_entries.size());
        for (size_t a = 0; a < m_entries.size(); ++a)
            m_exists[a] = std::filesystem::exists(tool.assetsRoot() / "animations" / tool.modelId() / (m_entries[a].name + ".bqanim"));
    }
    if (ImGui::BeginTable("anims", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY, ImVec2(0, 200)))
    {
        ImGui::TableSetupColumn("##pick", ImGuiTableColumnFlags_WidthFixed, 22.0f);
        ImGui::TableSetupColumn("Clip name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Loop", ImGuiTableColumnFlags_WidthFixed, 34.0f);
        ImGui::TableSetupColumn("##go", ImGuiTableColumnFlags_WidthFixed, 150.0f);
        for (size_t a = 0; a < m_entries.size(); ++a)
        {
            Entry& e = m_entries[a];
            ImGui::PushID(static_cast<int>(a));
            ImGui::TableNextRow();
            if (static_cast<i32>(a) == m_previewAnim) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, IM_COL32(90, 75, 30, 160));
            ImGui::TableNextColumn();
            ImGui::Checkbox("##p", &e.pick);
            ImGui::TableNextColumn();
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%s", e.name.c_str());
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::InputText("##n", buf, sizeof(buf))) e.name = buf;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s, %.2f s", m_asset->animations[a].name.c_str(), m_asset->animations[a].length);
            const bool exists = a < m_exists.size() && m_exists[a];
            ImGui::TableNextColumn();
            ImGui::Checkbox("##l", &e.loop);
            ImGui::TableNextColumn();
            if (ImGui::SmallButton("Preview")) m_previewAnim = static_cast<i32>(a), m_previewQueued = true;
            ImGui::SameLine();
            ImGui::TextDisabled("%.2fs", m_asset->animations[a].length);
            if (exists)
            {
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.3f, 1.0f), "exists");
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    for (const auto& n : m_notes) ImGui::TextDisabled("%s", n.c_str());
    size_t picked = 0;
    for (const auto& e : m_entries) picked += e.pick;
    ImGui::BeginDisabled(!picked || tool.modelId().empty());
    if (ImGui::Button(std::format("Import {} clip(s) to animations/{}/", picked, tool.modelId()).c_str())) m_importQueued = true;
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::Checkbox("Overwrite existing", &m_overwrite);
}

// ---- skeleton overlay --------------------------------------------------------------------------

void GltfImporter::appendSkeleton(model::ModelDrawList& out, const AnimTool& tool) const
{
    if (!open || !m_showSkeleton || !m_asset) return;
    std::vector<model::NodeTransform> local;
    if (m_previewAnim >= 0)
        m_asset->sample(m_asset->animations[static_cast<size_t>(m_previewAnim)], std::min(tool.time, m_asset->animations[static_cast<size_t>(m_previewAnim)].length), local);
    else local = m_asset->restLocals();
    std::vector<glm::mat4> world;
    m_asset->globals(local, world);

    // Scaled to the model's height and turned to face -Z, standing at its left (screen right in the front view).
    float top = 0.0f;
    for (size_t b = 0; b < world.size(); ++b)
        if (m_asset->isBone(b)) top = std::max(top, world[b][3].y);
    const auto& m = tool.previewModel();
    const float height = std::max(0.1f, m.boundsMax.y - m.boundsMin.y);
    const float scale = top > 1e-3f ? height / top : 1.0f;
    const float yaw[] = {glm::pi<float>(), 0.0f, glm::half_pi<float>(), -glm::half_pi<float>()};
    const glm::quat C = glm::angleAxis(yaw[std::min<u8>(m_settings.sourceFacing, 3)], glm::vec3(0, 1, 0));
    const float side = std::max(0.8f, (m.boundsMax.x - m.boundsMin.x) * 0.5f + 0.6f);

    std::vector<u8> mappedBone(m_asset->bones.size(), 0);
    for (size_t n = 0; n < m_settings.map.size(); ++n)
        if (m_settings.map[n] >= 0 && static_cast<size_t>(m_settings.map[n]) < mappedBone.size())
            mappedBone[static_cast<size_t>(m_settings.map[n])] = tool.selected == static_cast<i32>(n) ? 2 : 1;

    model::Model sk;
    std::vector<glm::mat4> mats;
    for (size_t b = 0; b < m_asset->bones.size(); ++b)
    {
        // Bone to the nearest bone above it; mesh holders and helpers are skipped.
        if (!m_asset->isBone(b)) continue;
        i32 p = m_asset->bones[b].parent;
        while (p >= 0 && !m_asset->isBone(static_cast<size_t>(p))) p = m_asset->bones[static_cast<size_t>(p)].parent;
        if (p < 0) continue;
        const glm::vec3 a = C * glm::vec3(world[static_cast<size_t>(p)][3]) * scale, c = C * glm::vec3(world[b][3]) * scale;
        const float len = glm::length(c - a);
        if (len < 1e-4f) continue;
        model::ModelNode node;
        node.name = m_asset->bones[b].name;
        node.primitive = model::Primitive::Box;
        const float thick = mappedBone[static_cast<size_t>(p)] ? 0.035f : 0.018f;
        node.size = {thick, len, thick};
        const u8 state = mappedBone[static_cast<size_t>(p)];
        const u32 col = state == 2 ? 0xFFFFFFFFu : state == 1 ? 0xE0B040FFu : 0x7A8090FFu;
        node.faceColor.fill(col);
        sk.nodes.push_back(node);
        // A box from parent joint to this joint: +Y along the bone.
        const glm::vec3 dir = (c - a) / len;
        glm::quat q;
        const float d = glm::dot(glm::vec3(0, 1, 0), dir);
        if (d < -0.9999f) q = glm::angleAxis(glm::pi<float>(), glm::vec3(1, 0, 0));
        else
        {
            const glm::vec3 x = glm::cross(glm::vec3(0, 1, 0), dir);
            q = glm::normalize(glm::quat(1.0f + d, x.x, x.y, x.z));
        }
        mats.push_back(glm::translate(glm::mat4(1.0f), (a + c) * 0.5f) * glm::mat4_cast(q));
    }
    if (sk.nodes.empty()) return;
    model::appendModel(out, sk, mats, glm::translate(glm::mat4(1.0f), glm::vec3(-side, 0.0f, 0.0f)), sk.slotColors, nullptr);
}

// ---- Editor --import-gltf ----------------------------------------------------------------------

int importGltf(const std::string& file, const CommandLine& cli, const vfs::WorkspacePaths& paths)
{
    const std::string modelId = cli.getOr("model", "humanoid");
    std::vector<u8> bytes;
    if (!readFileBytes(paths.assetsRoot / "models" / (modelId + ".bqmodel"), bytes))
    {
        std::fprintf(stderr, "no model %s\n", modelId.c_str());
        return 1;
    }
    auto mr = model::readModel(bytes);
    if (!mr.model)
    {
        std::fprintf(stderr, "%s.bqmodel: %s\n", modelId.c_str(), mr.error.c_str());
        return 1;
    }
    const model::Model& m = *mr.model;
    auto gr = model::readGltfFile(file);
    if (!gr.asset)
    {
        std::fprintf(stderr, "%s: %s\n", file.c_str(), gr.error.c_str());
        return 1;
    }
    const model::GltfAsset& a = *gr.asset;
    model::RetargetSettings s;
    s.map = model::autoMapBones(a, m);
    model::chooseReference(a, s);
    const auto settingsFile = cli.has("settings") ? std::filesystem::path(cli.getOr("settings", "")) : retargetSettingsFile(paths, file, modelId);
    if (std::filesystem::exists(settingsFile))
    {
        if (!model::parseRetargetSettings(readText(settingsFile), a, m, s))
        {
            std::fprintf(stderr, "%s: not retarget settings\n", settingsFile.generic_string().c_str());
            return 1;
        }
        std::printf("settings: %s\n", settingsFile.generic_string().c_str());
    }
    std::printf("map (%s node <- bone):\n", modelId.c_str());
    for (size_t n = 0; n < m.nodes.size(); ++n)
        std::printf("  %-16s <- %s\n", m.nodes[n].name.c_str(), s.map[n] >= 0 ? a.bones[static_cast<size_t>(s.map[n])].name.c_str() : "-");
    if (cli.has("list"))
    {
        for (size_t i = 0; i < a.animations.size(); ++i)
            std::printf("animation %-24s -> %-12s %.2f s\n", a.animations[i].name.c_str(), model::clipNameFor(a, i).c_str(), a.animations[i].length);
        return 0;
    }
    const std::filesystem::path out = cli.has("out") ? std::filesystem::path(cli.getOr("out", "")) : paths.assetsRoot / "animations" / modelId;
    const std::string only = cli.getOr("anims", "");
    int written = 0;
    for (size_t i = 0; i < a.animations.size(); ++i)
    {
        const std::string name = model::clipNameFor(a, i);
        if (!only.empty() && ("," + only + ",").find("," + name + ",") == std::string::npos) continue;
        std::vector<std::string> notes;
        model::Clip c = model::retargetAnimation(a, a.animations[i], m, s, &notes);
        c.name = name;
        c.loop = model::looksLooping(c);
        std::string err = model::validate(c);
        const auto dest = out / (name + ".bqanim");
        if (err.empty()) err = writeFileAtomic(dest, model::writeClip(c));
        if (!err.empty())
        {
            std::fprintf(stderr, "%s: %s\n", name.c_str(), err.c_str());
            return 1;
        }
        size_t keys = 0;
        for (const auto& t : c.tracks) keys += t.keys.size();
        std::printf("%s: %zu tracks, %zu keys, %.2f s%s\n", dest.generic_string().c_str(), c.tracks.size(), keys, c.length, c.loop ? ", loops" : "");
        for (const auto& n : notes) std::printf("  note: %s\n", n.c_str());
        ++written;
    }
    return written ? 0 : 1;
}

} // namespace bq::editor
