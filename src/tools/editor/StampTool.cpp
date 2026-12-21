#include "StampTool.h"

#include "EditorDraw.h"

#include "bq/core/Log.h"
#include "bq/vfs/LooseFileSource.h"
#include "bq/vfx/ParticleAtlas.h"
#include "bq/world/BlockRegistry.h"
#include "bq/worldgen/Dungeon.h"
#include "bq/worldgen/TownData.h"
#include "gpu/Renderer.h"

#include <SDL3/SDL.h>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/vector_relational.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <unordered_set>

namespace bq::editor
{

namespace
{

constexpr std::array<const char*, 8> kStampTypes = {"camp", "ruin", "shrine", "outpost", "village", "dungeon_entrance", "dungeon_room", "town_part"};
constexpr std::array<const char*, 5> kRoomRoles = {"entrance", "corridor", "combat", "treasure", "boss"};
constexpr std::array<const char*, 4> kOrientNames = {"N", "E", "S", "W"};
constexpr std::array<StampMarkerType, 6> kMarkerTypes = {StampMarkerType::MobSpawn, StampMarkerType::LootChest, StampMarkerType::NpcAnchor,
    StampMarkerType::CraftingStation, StampMarkerType::Interactive, StampMarkerType::Custom};
constexpr std::array<StampZoneType, 5> kZoneTypes = {StampZoneType::DungeonEntry, StampZoneType::DungeonExit, StampZoneType::Trigger, StampZoneType::NoAggro, StampZoneType::Custom};

// Merge keys for settings typed or dragged in panels (one undo step per field edit).
constexpr u64 kKeyId = 0x53540001, kKeyAnchor = 0x53540002, kKeyBlend = 0x53540003, kKeyPlacement = 0x53540004, kKeyRoom = 0x53540005,
              kKeyTown = 0x53540006, kKeyMarker = 0x53540100, kKeyDecor = 0x53540200, kKeyVfx = 0x53540300, kKeyZone = 0x53540400;

bool isRampShape(VoxelShape s) { return s == VoxelShape::Ramp || s == VoxelShape::InnerCorner || s == VoxelShape::OuterCorner; }

// Uphill direction of a ramp facing `o` (x, z): a north ramp is full height on its north side.
glm::vec2 uphill(Orientation o)
{
    switch (o)
    {
        case Orientation::North: return {0.0f, -1.0f};
        case Orientation::East: return {1.0f, 0.0f};
        case Orientation::South: return {0.0f, 1.0f};
        default: return {-1.0f, 0.0f};
    }
}

ImU32 modeColor(StampMode m)
{
    switch (m)
    {
        case StampMode::Place: return IM_COL32(110, 240, 110, 255);
        case StampMode::Erase: return IM_COL32(250, 90, 80, 255);
        case StampMode::Paint: return IM_COL32(110, 170, 255, 255);
        case StampMode::Pick: return IM_COL32(255, 255, 255, 255);
        case StampMode::Select: return IM_COL32(250, 220, 90, 255);
        case StampMode::Zone: return IM_COL32(190, 130, 255, 255);
        default: return IM_COL32(120, 220, 255, 255);
    }
}

std::string joinTags(const std::vector<std::string>& tags)
{
    std::string out;
    for (size_t i = 0; i < tags.size(); ++i)
    {
        if (i > 0) out += ", ";
        out += tags[i];
    }
    return out;
}

std::vector<std::string> splitTags(std::string_view csv)
{
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos < csv.size())
    {
        const size_t comma = csv.find(',', pos);
        std::string_view part = comma == std::string_view::npos ? csv.substr(pos) : csv.substr(pos, comma - pos);
        while (!part.empty() && (part.front() == ' ' || part.front() == '\t')) part.remove_prefix(1);
        while (!part.empty() && (part.back() == ' ' || part.back() == '\t')) part.remove_suffix(1);
        if (!part.empty()) out.emplace_back(part);
        if (comma == std::string_view::npos) break;
        pos = comma + 1;
    }
    return out;
}

void drawWireCollider(const EditorContext& ctx, const glm::mat4& decWorld, const DecorationCollider& c, ImU32 col, float thickness)
{
    const glm::mat4 cm = decWorld * colliderLocalMatrix(c);
    switch (c.type)
    {
        case CollisionShapeType::Box:
            wireBox(ctx, cm * glm::scale(glm::mat4(1.0f), c.size), col, thickness);
            break;
        case CollisionShapeType::Sphere:
            wireSphere(ctx, cm, c.radius, col, thickness);
            break;
        case CollisionShapeType::Cylinder:
            wireCylinder(ctx, cm, c.radius, c.height, col, thickness);
            break;
        case CollisionShapeType::Capsule:
            wireCapsule(ctx, cm, c.radius, c.height, col, thickness);
            break;
    }
}

// Ends a merged edit when the widget that drove it lets go.
void breakWhenDone(edit::StampDocument& doc)
{
    if (ImGui::IsItemDeactivatedAfterEdit()) doc.breakMerge();
}

std::pair<glm::ivec3, glm::ivec3> ordered(glm::ivec3 a, glm::ivec3 b) { return {glm::min(a, b), glm::max(a, b)}; }

std::string joined(const std::vector<std::string>& v)
{
    std::string s;
    for (const auto& t : v) s += (s.empty() ? "" : ", ") + t;
    return s;
}

std::vector<std::string> splitTags(const char* text)
{
    std::vector<std::string> out;
    std::string cur;
    for (const char* c = text;; ++c)
    {
        if (*c == ',' || *c == ' ' || *c == '\0')
        {
            if (!cur.empty() && std::find(out.begin(), out.end(), cur) == out.end()) out.push_back(cur);
            cur.clear();
            if (*c == '\0') break;
        }
        else cur += *c;
    }
    return out;
}

// The first town type founded in one of a town part's biomes (any type if the part lists none).
const TownDef* townForPart(const GameContent& content, const StampMeta& m)
{
    for (const auto& t : content.worldgen.towns.towns())
    {
        if (!m.town || m.town->biomes.empty() || t.biomes.empty()) return &t;
        for (const auto& b : m.town->biomes)
            if (std::find(t.biomes.begin(), t.biomes.end(), b) != t.biomes.end()) return &t;
    }
    return nullptr;
}

// The "Town part" settings: what layout scripts query a part by (docs/TOWNS.md).
void drawTownPart(const GameContent& content, edit::StampDocument& doc, StampMeta& m)
{
    auto& town = *m.town;
    ImGui::SeparatorText("Town part");
    bool changed = false;
    if (ImGui::BeginCombo("District", town.district.c_str()))
    {
        for (const char* d : kTownDistricts)
            if (ImGui::Selectable(d, town.district == d)) town.district = d, changed = true;
        ImGui::EndCombo();
    }
    char tags[256];
    std::snprintf(tags, sizeof(tags), "%s", joined(town.tags).c_str());
    if (ImGui::InputText("Tags", tags, sizeof(tags))) town.tags = splitTags(tags), changed = true;
    breakWhenDone(doc);
    ImGui::SetItemTooltip("Comma-separated; scripts pick parts by tag, e.g. ctx.parts{district = \"house\", tag = \"row\"}");
    changed |= ImGui::Checkbox("Underground", &town.underground);
    ImGui::SetItemTooltip("Carved into rock: placed at the script's level, with no leveling or foundation");
    if (!town.underground)
    {
        changed |= ImGui::SliderInt("Max slope (m)", &m.placement.maxSlope, 0, 32);
        breakWhenDone(doc);
    }
    ImGui::TextUnformatted("Biomes (none ticked = any):");
    for (const auto& biome : content.worldgen.biomes)
    {
        auto it = std::find(town.biomes.begin(), town.biomes.end(), biome.name);
        bool on = it != town.biomes.end();
        if (ImGui::Checkbox(biome.name.c_str(), &on))
        {
            if (on) town.biomes.push_back(biome.name);
            else town.biomes.erase(it);
            changed = true;
        }
    }
    if (changed) doc.setMeta(m, kKeyTown);
    std::string users;
    for (const auto& t : content.worldgen.towns.towns())
        if (std::find(t.districts.begin(), t.districts.end(), town.district) != t.districts.end()) users += (users.empty() ? "" : ", ") + t.id;
    ImGui::TextDisabled("Towns with this district: %s", users.empty() ? "(none)" : users.c_str());
}

bool containsCaseInsensitive(std::string_view haystack, std::string_view needle)
{
    if (needle.empty()) return true;
    auto it = std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(), [](char a, char b)
    { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); });
    return it != haystack.end();
}

} // namespace

// ---- scene -------------------------------------------------------------------------------------

void StampScene::forget()
{
    m_chunks.clear();
    m_particles.clear();
    m_modelBlocks.clear();
    m_valid = false;
}

void StampScene::clear(client::Renderer& r)
{
    for (const auto& [c, lights] : m_chunks) r.uploadMesh(c, ChunkMesh{});
    forget();
}

void StampScene::mesh(const VoxelSampler& sampler, ChunkCoord c, client::Renderer& r, const BlockRegistry& blocks)
{
    const i32 scanAbove = std::max(64, m_size.y + 8);
    const ChunkMesh m = meshChunk(MeshInput::fromSampler(sampler, blocks, c, scanAbove), blocks);
    r.uploadMesh(c, m);
    if (m.empty()) m_chunks.erase(c);
    else m_chunks[c] = m.lights;
    if (m.particles.empty()) m_particles.erase(c);
    else m_particles[c] = m.particles;
    std::vector<MeshNode> blocksHere;
    for (const auto& n : m.nodes)
        if (n.modelBlock) blocksHere.push_back(n);
    if (blocksHere.empty()) m_modelBlocks.erase(c);
    else m_modelBlocks[c] = std::move(blocksHere);
}

void StampScene::update(const VoxelSampler& sampler, const edit::StampState& s, u64 revision, i32 lo, i32 hi, client::Renderer& r, const BlockRegistry& blocks)
{
    if (m_valid && revision == m_revision && lo == m_lo && hi == m_hi) return;
    const glm::ivec3 size = s.body.size;
    std::vector<ChunkCoord> dirty;
    if (!m_valid || size != m_size || lo != m_lo || hi != m_hi)
    {
        clear(r);
        m_size = size;
        dirty = edit::stampChunks(size);
    }
    else if (s.body.voxels != m_voxels)
    {
        // Every chunk column next to a changed cell: neighbours change faces and ambient
        // occlusion, and blocks above change sky light all the way down.
        std::unordered_set<u64> columns;
        for (size_t i = 0; i < s.body.voxels.size(); ++i)
        {
            if (s.body.voxels[i] == m_voxels[i]) continue;
            const i32 x = static_cast<i32>(i % static_cast<size_t>(size.x));
            const i32 z = static_cast<i32>((i / static_cast<size_t>(size.x)) % static_cast<size_t>(size.z));
            for (i32 dz = -1; dz <= 1; ++dz)
                for (i32 dx = -1; dx <= 1; ++dx)
                {
                    const i32 cx = floorDiv(x + dx, kChunkSize), cz = floorDiv(z + dz, kChunkSize);
                    columns.insert((static_cast<u64>(static_cast<u32>(cx)) << 32) | static_cast<u32>(cz));
                }
        }
        const i32 topChunk = (size.y - 1) / kChunkSize;
        const i32 maxCx = (size.x - 1) / kChunkSize, maxCz = (size.z - 1) / kChunkSize;
        for (u64 key : columns)
        {
            const i32 cx = static_cast<i32>(static_cast<u32>(key >> 32)), cz = static_cast<i32>(static_cast<u32>(key));
            if (cx < 0 || cz < 0 || cx > maxCx || cz > maxCz) continue;
            for (i32 cy = 0; cy <= topChunk; ++cy) dirty.push_back({cx, cy, cz});
        }
    }
    for (const auto& c : dirty) mesh(sampler, c, r, blocks);
    m_voxels = s.body.voxels;
    m_lo = lo;
    m_hi = hi;
    m_revision = revision;
    m_valid = true;
}

void StampScene::showChunks(const VoxelSampler& sampler, const std::vector<ChunkCoord>& chunks, client::Renderer& r, const BlockRegistry& blocks)
{
    clear(r);
    m_size = glm::ivec3(64);
    for (const auto& c : chunks) mesh(sampler, c, r, blocks);
    m_valid = false; // editing remeshes everything when it comes back
}

void StampScene::appendModels(const BlockRegistry& blocks, model::ModelLibrary& models, const model::ModelAtlas* atlas, model::ModelDrawList& out)
{
    auto rest = [&](const model::Model& m) -> const std::vector<glm::mat4>&
    {
        auto [it, fresh] = m_rest.try_emplace(&m);
        if (fresh) model::evaluate(m, nullptr, it->second);
        return it->second;
    };
    for (const auto& [c, list] : m_modelBlocks)
        for (const MeshNode& n : list)
        {
            if (out.draws.size() + 64 > client::kMaxModelInstances) return; // the renderer's cap
            const BlockDef& def = blocks.def(n.material);
            const model::Model* m = def.render == BlockRender::Model ? models.model(def.model) : nullptr;
            if (!m) continue;
            const glm::vec3 floor = glm::vec3(n.cell) + glm::vec3(0.5f, 0.0f, 0.5f);
            auto turn = [&](int quarter)
            { return glm::translate(glm::mat4(1.0f), floor) * glm::rotate(glm::mat4(1.0f), -glm::half_pi<float>() * static_cast<float>(quarter), {0.0f, 1.0f, 0.0f}); };
            const float sky = static_cast<float>(n.sky[0]) / 15.0f;
            const u8 l = static_cast<u8>(std::clamp(0.16f + 0.84f * sky * sky, 0.0f, 1.0f) * 255.0f + 0.5f);
            const u32 tint = (u32{l} << 24) | (u32{l} << 16) | (u32{l} << 8) | 0xFFu;
            model::appendModel(out, *m, rest(*m), turn(static_cast<int>(n.orient)), m->slotColors, atlas, tint);
            if (n.connect && !def.connectModel.empty())
                if (const model::Model* link = models.model(def.connectModel))
                    for (int s = 0; s < 4; ++s)
                        if (n.connect & (1u << s)) model::appendModel(out, *link, rest(*link), turn(s), link->slotColors, atlas, tint);
        }
}

void StampScene::appendLights(const BlockRegistry& blocks, glm::vec3 eye, float time, std::vector<client::GpuPointLight>& out) const
{
    std::vector<std::pair<float, MeshLight>> cands;
    for (const auto& [c, lights] : m_chunks)
        for (const auto& l : lights)
        {
            const glm::vec3 d = l.position - eye;
            cands.emplace_back(glm::dot(d, d), l);
        }
    std::sort(cands.begin(), cands.end(), [](const auto& a, const auto& b)
    { return a.first < b.first; });
    for (const auto& [d2, l] : cands)
    {
        if (out.size() >= client::kMaxPointLights) break;
        const auto& def = blocks.def(l.material);
        if (!def.light) continue;
        const auto& L = *def.light;
        const float phase = l.position.x * 12.9898f + l.position.z * 78.233f;
        const float wobble = 0.5f + 0.5f * std::sin(time * 11.0f + phase) * std::sin(time * 6.7f + phase * 0.37f);
        client::GpuPointLight g{};
        g.posRadius[0] = l.position.x;
        g.posRadius[1] = l.position.y;
        g.posRadius[2] = l.position.z;
        g.posRadius[3] = L.radius;
        g.colorIntensity[0] = L.color[0];
        g.colorIntensity[1] = L.color[1];
        g.colorIntensity[2] = L.color[2];
        g.colorIntensity[3] = L.intensity * (1.0f - L.flicker * 0.45f * wobble);
        out.push_back(g);
    }
}

// ---- files -------------------------------------------------------------------------------------

StampTool::StampTool(const GameContent& c) : DocumentTool(c.blockRegistry), content(&c)
{
    if (auto stone = c.blockRegistry.find("stone")) block = *stone;
    newDocument();
}

std::filesystem::path StampTool::suggestedPath(const vfs::WorkspacePaths& p) const
{
    const std::string id = doc.state().meta.id.empty() ? "untitled" : doc.state().meta.id;
    return folder(p) / id / (id + ".stamp.json");
}

std::filesystem::path StampTool::newFilePath(const vfs::WorkspacePaths& p, const std::string& name) const
{
    if (name.find('/') != std::string::npos) return folder(p) / (name + extension());
    return folder(p) / name / (name + extension());
}

void StampTool::nameNew(const std::string& id)
{
    StampMeta m = doc.state().meta;
    m.id = id;
    doc.setMeta(m);
}

void StampTool::resetView()
{
    const glm::ivec3 size = doc.size();
    cutLayer = std::max(0, size.y - 1);
    solo = false;
    hasSelection = false;
    pasting = false;
    selectedMarker = -1;
    selectedDecor = -1;
    selectedCollider = -1;
    selectedVfx = -1;
    m_vfxSyncRevision = ~0ull;
    highlight.reset();
    m_dragging = false;
    m_lastStrokeCell.reset();
    m_resize = size;
    m_shift = glm::ivec3(0);
    m_issuesRevision = ~0ull;
    m_previewOn = false;
}

void StampTool::newDocument()
{
    doc.newStamp("untitled", {9, 6, 9});
    path.clear();
    resetView();
}

std::string StampTool::openFile(const std::filesystem::path& file)
{
    std::vector<u8> bytes;
    if (!readFileBytes(file, bytes)) return "can't read " + file.string();
    // A body_file sits next to the JSON: give the loader a VFS over that folder.
    vfs::Vfs local;
    local.mount("assets", std::make_unique<vfs::LooseFileSource>(file.parent_path()));
    const std::string text(bytes.begin(), bytes.end());
    if (auto err = doc.open(text, &local, "assets:/" + file.filename().string()); !err.empty()) return err;
    path = file;
    resetView();
    return {};
}

std::string StampTool::saveFile(const std::filesystem::path& file)
{
    const auto saved = doc.save();
    if (!saved.error.empty()) return saved.error;
    if (saved.binary())
        if (auto err = writeFileAtomic(file.parent_path() / saved.bodyFile, saved.body); !err.empty()) return err;
    if (auto err = writeFileAtomic(file, saved.json); !err.empty()) return err;
    doc.markSaved();
    path = file;
    return {};
}

bool StampTool::focusBounds(glm::vec3& lo, glm::vec3& hi) const
{
    if (m_previewOn && m_preview.ready())
    {
        lo = m_preview.boundsMin() - glm::vec3(4.0f);
        hi = m_preview.boundsMax() + glm::vec3(4.0f);
        return true;
    }
    lo = glm::vec3(0.0f);
    hi = glm::vec3(doc.size());
    return true;
}

// ---- brushes -----------------------------------------------------------------------------------

Voxel StampTool::ink() const
{
    if (inkKind == StampInk::Air) return Voxel::air();
    if (inkKind == StampInk::Keep) return kStampKeepVoxel;
    const auto& def = content->blockRegistry.def(block);
    VoxelShape s = shape;
    if ((s == VoxelShape::Partial && !def.allowPartial) || (isRampShape(s) && !def.allowRamp) || def.render != BlockRender::Cube) s = VoxelShape::Full;
    return Voxel::make(block, s, s == VoxelShape::Partial ? height : HeightLevel::Full, orient);
}

std::optional<glm::ivec3> StampTool::cursorCell(const edit::StampPick& pick) const
{
    if (!pick.hit) return std::nullopt;
    glm::ivec3 c;
    switch (mode)
    {
        case StampMode::Erase:
        case StampMode::Paint:
        case StampMode::Pick:
            if (pick.voxel) c = pick.cell;
            else if (brush != StampBrush::Voxel && mode != StampMode::Pick) c = pick.place();
            else return std::nullopt;
            break;
        case StampMode::Select: c = pick.voxel ? pick.cell : pick.place(); break;
        default: c = pick.place(); break;
    }
    if (!doc.inside(c)) return std::nullopt;
    return c;
}

void StampTool::applyClick(EditorContext& ctx, const edit::StampPick& pick)
{
    const auto cell = cursorCell(pick);
    if (!cell) return;
    const glm::ivec3 c = *cell;
    switch (mode)
    {
        case StampMode::Place:
            if (brush == StampBrush::Flood) doc.floodFillLayer(c, ink());
            else doc.setVoxel(c, ink());
            break;
        case StampMode::Erase:
            if (brush == StampBrush::Flood) doc.floodFillLayer(c, kStampKeepVoxel);
            else doc.setVoxel(c, kStampKeepVoxel, m_strokeKey);
            break;
        case StampMode::Paint:
        {
            if (inkKind != StampInk::Block) break;
            const Voxel v = doc.at(c);
            if (brush == StampBrush::Flood)
            {
                if (v != kStampKeepVoxel && !v.isEmpty()) doc.floodFillLayer(c, Voxel::make(block, v.shape(), v.height(), v.orientation()));
            }
            else doc.paint(c, c, block, m_strokeKey);
            break;
        }
        case StampMode::Pick:
        {
            const Voxel v = doc.at(c);
            if (v == kStampKeepVoxel) inkKind = StampInk::Keep;
            else if (v.isEmpty()) inkKind = StampInk::Air;
            else
            {
                inkKind = StampInk::Block;
                block = v.material();
                shape = v.shape();
                if (shape == VoxelShape::Partial) height = v.height();
                orient = v.orientation();
            }
            mode = StampMode::Place;
            ctx.status(std::format("Picked {}", inkKind == StampInk::Block ? content->blockRegistry.def(block).name : (inkKind == StampInk::Air ? "air" : "keep terrain")));
            break;
        }
        case StampMode::Marker:
            if (ImGui::GetIO().KeyShift && selectedMarker >= 0 && selectedMarker < static_cast<int>(doc.state().meta.markers.size()))
            {
                StampMarker m = doc.state().meta.markers[static_cast<size_t>(selectedMarker)];
                m.pos = c;
                doc.setMarker(static_cast<size_t>(selectedMarker), m);
            }
            else if (doc.addMarker({kMarkerTypes[static_cast<size_t>(markerType)], c, markerTag}))
                selectedMarker = static_cast<int>(doc.state().meta.markers.size()) - 1;
            break;
        case StampMode::Door:
        {
            StampMeta m = doc.state().meta;
            if (!m.room)
            {
                ctx.status("Doorways are for dungeon rooms: set the type to dungeon_room first");
                break;
            }
            m.room->doors.push_back({c, orient});
            doc.setMeta(m);
            break;
        }
        case StampMode::Anchor:
        {
            StampMeta m = doc.state().meta;
            m.anchor = c;
            doc.setMeta(m);
            break;
        }
        case StampMode::Decor:
        {
            auto snap = [&](float v)
            { return decorSnap > 0.0f ? std::round(v / decorSnap) * decorSnap : v; };
            glm::vec3 p(snap(static_cast<float>(c.x) + 0.5f), static_cast<float>(c.y), snap(static_cast<float>(c.z) + 0.5f));
            p = glm::clamp(p, glm::vec3(0.0f), glm::vec3(doc.size()));
            if (ImGui::GetIO().KeyShift && selectedDecor >= 0 && selectedDecor < static_cast<int>(doc.state().meta.decorations.size()))
            {
                StampDecoration d = doc.state().meta.decorations[static_cast<size_t>(selectedDecor)];
                d.pos = p;
                doc.setDecoration(static_cast<size_t>(selectedDecor), d);
            }
            else if (newDecorModel[0])
            {
                StampDecoration d;
                d.model = newDecorModel;
                d.pos = p;
                d.yaw = decorYaw;
                if (doc.addDecoration(d)) selectedDecor = static_cast<int>(doc.state().meta.decorations.size()) - 1;
            }
            break;
        }
        case StampMode::Vfx:
        {
            auto snap = [&](float v)
            { return decorSnap > 0.0f ? std::round(v / decorSnap) * decorSnap : v; };
            glm::vec3 p(snap(static_cast<float>(c.x) + 0.5f), static_cast<float>(c.y) + 0.5f, snap(static_cast<float>(c.z) + 0.5f));
            p = glm::clamp(p, glm::vec3(0.0f), glm::vec3(doc.size()));
            if (ImGui::GetIO().KeyShift && selectedVfx >= 0 && selectedVfx < static_cast<int>(doc.state().meta.vfx.size()))
            {
                StampVfx v = doc.state().meta.vfx[static_cast<size_t>(selectedVfx)];
                v.pos = p;
                doc.setVfx(static_cast<size_t>(selectedVfx), v);
            }
            else if (newVfxEffect[0])
            {
                StampVfx v;
                v.effect = newVfxEffect;
                v.pos = p;
                v.yaw = decorYaw;
                if (doc.addVfx(v)) selectedVfx = static_cast<int>(doc.state().meta.vfx.size()) - 1;
            }
            break;
        }
        default: break;
    }
}

void StampTool::applyDrag(glm::ivec3 a, glm::ivec3 b)
{
    if (mode == StampMode::Zone)
    {
        auto [lo, hi] = ordered(a, b);
        if (lo.y == hi.y) hi.y = std::min(lo.y + 2, std::max(0, doc.size().y - 1));
        if (doc.addZone({kZoneTypes[static_cast<size_t>(zoneType)], lo, hi, zoneTag}))
            selectedZone = static_cast<int>(doc.state().meta.zones.size()) - 1;
        return;
    }
    if (mode == StampMode::Paint)
    {
        if (inkKind == StampInk::Block) doc.paint(a, b, block);
        return;
    }
    if (mode != StampMode::Place && mode != StampMode::Erase) return;
    const Voxel v = mode == StampMode::Erase ? kStampKeepVoxel : ink();
    if (brush == StampBrush::Line) doc.line(a, b, v);
    else doc.fillBox(a, b, v, brush == StampBrush::HollowBox);
}

void StampTool::shortcuts(EditorContext& ctx)
{
    const ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput) return;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    {
        pasting = false;
        m_dragging = false;
        hasSelection = false;
        selectedCollider = -1;
    }
    if (m_previewOn) return;
    if (!io.KeyCtrl && !ImGui::IsMouseDown(ImGuiMouseButton_Right) && (mode == StampMode::Decor || mode == StampMode::Vfx))
    {
        if (ctx.gizmo)
        {
            if (ImGui::IsKeyPressed(ImGuiKey_Q, false)) ctx.gizmo->mode = GizmoMode::Select;
            if (ImGui::IsKeyPressed(ImGuiKey_W, false)) ctx.gizmo->mode = GizmoMode::Move;
            if (ImGui::IsKeyPressed(ImGuiKey_E, false)) ctx.gizmo->mode = GizmoMode::Rotate;
            if (ImGui::IsKeyPressed(ImGuiKey_R, false)) ctx.gizmo->mode = GizmoMode::Scale;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Delete, false))
        {
            if (selectedDecor >= 0 && selectedDecor < static_cast<int>(doc.state().meta.decorations.size()))
            {
                const auto& curD = doc.state().meta.decorations[static_cast<size_t>(selectedDecor)];
                if (selectedCollider >= 0 && selectedCollider < static_cast<int>(curD.colliders.size()))
                {
                    StampDecoration d = curD;
                    d.colliders.erase(d.colliders.begin() + selectedCollider);
                    doc.setDecoration(static_cast<size_t>(selectedDecor), d);
                    if (selectedCollider >= static_cast<int>(d.colliders.size())) selectedCollider = -1;
                }
                else
                {
                    doc.removeDecoration(static_cast<size_t>(selectedDecor));
                    selectedDecor = -1;
                    selectedCollider = -1;
                }
            }
            else if (selectedVfx >= 0 && selectedVfx < static_cast<int>(doc.state().meta.vfx.size()))
            {
                doc.removeVfx(static_cast<size_t>(selectedVfx));
                selectedVfx = -1;
            }
        }
    }
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false) && (mode == StampMode::Decor || mode == StampMode::Vfx))
    {
        if (selectedDecor >= 0 && selectedDecor < static_cast<int>(doc.state().meta.decorations.size()))
        {
            const int created = doc.duplicateDecoration(static_cast<size_t>(selectedDecor));
            if (created >= 0) selectedDecor = created;
        }
    }
    if (!io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_R, false) && !ImGui::IsMouseDown(ImGuiMouseButton_Right) &&
        mode != StampMode::Decor && mode != StampMode::Vfx)
    {
        const int dir = io.KeyShift ? 3 : 1;
        if (pasting) clipboard = edit::rotateClipboard(clipboard, dir);
        else orient = static_cast<Orientation>((static_cast<int>(orient) + dir) % 4);
    }
    if (!io.KeyCtrl && !ImGui::IsMouseDown(ImGuiMouseButton_Right))
    {
        constexpr std::array<std::pair<ImGuiKey, StampMode>, 11> keys = {{{ImGuiKey_1, StampMode::Place}, {ImGuiKey_2, StampMode::Erase},
            {ImGuiKey_3, StampMode::Paint}, {ImGuiKey_4, StampMode::Pick}, {ImGuiKey_5, StampMode::Select}, {ImGuiKey_6, StampMode::Marker},
            {ImGuiKey_Z, StampMode::Zone}, {ImGuiKey_7, StampMode::Door}, {ImGuiKey_8, StampMode::Anchor}, {ImGuiKey_9, StampMode::Decor},
            {ImGuiKey_0, StampMode::Vfx}}};
        for (const auto& [k, m] : keys)
            if (ImGui::IsKeyPressed(k, false)) mode = m;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_PageUp)) cutLayer = std::min(cutLayer + 1, doc.size().y - 1);
    if (ImGui::IsKeyPressed(ImGuiKey_PageDown)) cutLayer = std::max(cutLayer - 1, 0);
    if (io.KeyCtrl && hasSelection && ImGui::IsKeyPressed(ImGuiKey_C, false))
    {
        clipboard = doc.copy(selA, selB);
        ctx.status(std::format("Copied {} x {} x {}", clipboard.size.x, clipboard.size.y, clipboard.size.z));
    }
    if (io.KeyCtrl && hasSelection && ImGui::IsKeyPressed(ImGuiKey_X, false)) doc.cut(selA, selB, clipboard);
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V, false) && !clipboard.empty()) pasting = true;
    if (hasSelection && ImGui::IsKeyPressed(ImGuiKey_Delete, false)) doc.fillBox(selA, selB, kStampKeepVoxel);
}

// ---- viewport ----------------------------------------------------------------------------------

void StampTool::drawViewport(EditorContext& ctx)
{
    shortcuts(ctx);
    drawViewportToolbar(ctx);
    const auto& s = doc.state();
    const glm::ivec3 size = doc.size();

    if (m_previewOn)
    {
        if (m_preview.ready())
        {
            wireAabb(ctx, m_preview.boundsMin(), m_preview.boundsMax(), IM_COL32(240, 220, 140, 160));
            label(ctx, m_preview.boundsMax() + glm::vec3(0.0f, 0.5f, 0.0f), IM_COL32(240, 220, 140, 255),
                std::format("{} (turned {} deg)", s.meta.id, m_preview.placement().rotation * 90).c_str());
        }
        return;
    }

    // Bounds and the layer being worked on.
    wireAabb(ctx, glm::vec3(0.0f), glm::vec3(size), IM_COL32(240, 220, 140, 200));
    const i32 L = cutLayer;
    const float ly = static_cast<float>(L);
    if (showLayerCells && size.x * size.z <= 128 * 128)
    {
        for (i32 x = 0; x <= size.x; ++x) wireLine(ctx, {x, ly, 0}, {x, ly, size.z}, IM_COL32(150, 190, 255, 40), 1.0f);
        for (i32 z = 0; z <= size.z; ++z) wireLine(ctx, {0, ly, z}, {size.x, ly, z}, IM_COL32(150, 190, 255, 40), 1.0f);
        for (i32 z = 0; z < size.z; ++z)
            for (i32 x = 0; x < size.x; ++x)
                if (doc.at({x, L, z}) == Voxel::air())
                    fillQuadY(ctx, ly + 0.02f, {x + 0.1f, z + 0.1f}, {x + 0.9f, z + 0.9f}, IM_COL32(255, 150, 60, 60));
    }
    label(ctx, {static_cast<float>(size.x) + 0.3f, ly, 0.0f}, IM_COL32(150, 190, 255, 220), std::format("layer {}{}", L, solo ? " (solo)" : "").c_str());

    // Anchor, markers, doors.
    const glm::vec3 anchor = glm::vec3(s.meta.anchor);
    wireAabb(ctx, anchor + glm::vec3(0.3f, 0.0f, 0.3f), anchor + glm::vec3(0.7f, 0.1f, 0.7f), IM_COL32(255, 255, 255, 230));
    label(ctx, anchor + glm::vec3(0.5f, 0.0f, 0.5f), IM_COL32(255, 255, 255, 230), "anchor");
    for (size_t i = 0; i < s.meta.markers.size(); ++i)
    {
        const auto& m = s.meta.markers[i];
        const bool sel = static_cast<int>(i) == selectedMarker;
        const ImU32 col = sel ? IM_COL32(255, 255, 120, 255) : IM_COL32(120, 220, 255, 230);
        const glm::vec3 p = glm::vec3(m.pos);
        wireAabb(ctx, p + glm::vec3(0.2f), p + glm::vec3(0.8f), col, sel ? 2.5f : 1.5f);
        label(ctx, p + glm::vec3(0.5f, 1.0f, 0.5f), col, std::format("{} {}", edit::markerTypeName(m.type), m.tag).c_str());
    }
    for (size_t i = 0; i < s.meta.zones.size(); ++i)
    {
        const auto& z = s.meta.zones[i];
        const bool sel = static_cast<int>(i) == selectedZone;
        const ImU32 baseCol = z.type == StampZoneType::DungeonEntry ? IM_COL32(190, 130, 255, 230) :
            z.type == StampZoneType::DungeonExit                    ? IM_COL32(90, 235, 190, 230) :
            z.type == StampZoneType::Trigger                        ? IM_COL32(255, 145, 70, 230) :
            z.type == StampZoneType::NoAggro                        ? (z.enabled ? IM_COL32(100, 200, 255, 230) : IM_COL32(120, 150, 170, 160)) :
                                                                      IM_COL32(240, 200, 100, 220);
        const ImU32 col = sel ? IM_COL32(255, 240, 120, 255) : baseCol;
        const glm::vec3 lo = glm::vec3(z.min), hi = glm::vec3(z.max + 1);
        wireAabb(ctx, lo + glm::vec3(0.03f), hi - glm::vec3(0.03f), col, sel ? 2.6f : 1.8f);
        fillQuadY(ctx, lo.y + 0.03f, {lo.x + 0.05f, lo.z + 0.05f}, {hi.x - 0.05f, hi.z - 0.05f}, (col & 0x00FFFFFFu) | (sel ? 0x50000000u : 0x2E000000u));
        label(ctx, {(lo.x + hi.x) * 0.5f, hi.y + 0.15f, (lo.z + hi.z) * 0.5f}, col,
            z.tag.empty() ? std::string(stampZoneTypeName(z.type)).c_str() : std::format("{} ({})", stampZoneTypeName(z.type), z.tag).c_str());
    }
    const auto decMats = evaluateDecorations(s.meta.decorations);
    for (size_t i = 0; i < s.meta.decorations.size(); ++i)
    {
        const auto& d = s.meta.decorations[i];
        const bool sel = static_cast<int>(i) == selectedDecor;
        const glm::vec3 wp = glm::vec3(decMats[i][3]);
        if (sel || mode == StampMode::Decor)
        {
            const ImU32 col = sel ? IM_COL32(255, 230, 100, 255) : IM_COL32(180, 235, 160, 140);
            glm::vec3 bmin(-0.22f, 0.0f, -0.22f), bmax(0.22f, 0.45f, 0.22f);
            if (m_models)
                if (const model::Model* m = m_models->model(d.model))
                {
                    bmin = m->boundsMin;
                    bmax = m->boundsMax;
                }
            glm::vec3 wmin(1e9f), wmax(-1e9f);
            for (int c = 0; c < 8; ++c)
            {
                const glm::vec3 corner(c & 1 ? bmax.x : bmin.x, c & 2 ? bmax.y : bmin.y, c & 4 ? bmax.z : bmin.z);
                const glm::vec3 wc = glm::vec3(decMats[i] * glm::vec4(corner, 1.0f));
                wmin = glm::min(wmin, wc);
                wmax = glm::max(wmax, wc);
            }
            wireAabb(ctx, wmin, wmax, col, sel ? 2.2f : 1.0f);
            if (d.parent >= 0 && static_cast<size_t>(d.parent) < decMats.size())
                wireLine(ctx, glm::vec3(decMats[static_cast<size_t>(d.parent)][3]), wp, IM_COL32(120, 210, 255, 180), 1.5f);
            if (sel)
                label(ctx, {wp.x, wmax.y + 0.18f, wp.z}, col, d.name.empty() ? d.model.c_str() : d.name.c_str());
        }
        if (showColliders && !d.colliders.empty() && (sel || mode == StampMode::Decor))
        {
            for (size_t ci = 0; ci < d.colliders.size(); ++ci)
            {
                const bool csel = sel && static_cast<int>(ci) == selectedCollider;
                const ImU32 ccol = csel ? IM_COL32(255, 190, 60, 255) :
                    sel                 ? IM_COL32(80, 240, 220, 230) :
                                          IM_COL32(70, 200, 190, 130);
                drawWireCollider(ctx, decMats[i], d.colliders[ci], ccol, csel ? 2.5f : sel ? 2.0f :
                                                                                             1.2f);
            }
        }
    }
    for (size_t i = 0; i < s.meta.vfx.size(); ++i)
    {
        const auto& v = s.meta.vfx[i];
        const bool sel = static_cast<int>(i) == selectedVfx;
        const glm::vec3 wp = glm::vec3(evaluateStampVfx(v, decMats)[3]);
        const ImU32 col = sel ? IM_COL32(255, 180, 90, 255) : IM_COL32(255, 140, 220, 200);
        wireLine(ctx, wp - glm::vec3(0.2f, 0, 0), wp + glm::vec3(0.2f, 0, 0), col, sel ? 2.5f : 1.5f);
        wireLine(ctx, wp - glm::vec3(0, 0.2f, 0), wp + glm::vec3(0, 0.2f, 0), col, sel ? 2.5f : 1.5f);
        wireLine(ctx, wp - glm::vec3(0, 0, 0.2f), wp + glm::vec3(0, 0, 0.2f), col, sel ? 2.5f : 1.5f);
        if (v.parent >= 0 && static_cast<size_t>(v.parent) < decMats.size())
            wireLine(ctx, glm::vec3(decMats[static_cast<size_t>(v.parent)][3]), wp, IM_COL32(255, 160, 220, 180), 1.5f);
        if (sel || mode == StampMode::Vfx) label(ctx, wp + glm::vec3(0.0f, 0.35f, 0.0f), col, v.effect.c_str());
    }
    if (s.meta.room)
        for (const auto& d : s.meta.room->doors)
        {
            const bool alongX = d.dir == Orientation::North || d.dir == Orientation::South;
            const glm::vec3 p = glm::vec3(d.pos);
            const glm::vec3 lo = alongX ? p - glm::vec3(1, 0, 0) : p - glm::vec3(0, 0, 1);
            const glm::vec3 hi = (alongX ? p + glm::vec3(2, 3, 1) : p + glm::vec3(1, 3, 2));
            wireAabb(ctx, lo, hi, IM_COL32(120, 255, 160, 230), 2.0f);
            const glm::vec2 u = uphill(d.dir);
            const glm::vec3 c = p + glm::vec3(0.5f, 0.05f, 0.5f);
            wireLine(ctx, c, c + glm::vec3(u.x, 0.0f, u.y) * 1.5f, IM_COL32(120, 255, 160, 255), 2.5f);
            label(ctx, p + glm::vec3(0.5f, 3.2f, 0.5f), IM_COL32(120, 255, 160, 255), std::format("door {}", kOrientNames[static_cast<size_t>(d.dir)]).c_str());
        }
    if (highlight)
    {
        const float pulse = 0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * 6.0f);
        wireAabb(ctx, glm::vec3(*highlight) - 0.05f, glm::vec3(*highlight) + 1.05f, IM_COL32(255, 60, 60, static_cast<int>(120 + 135 * pulse)), 3.0f);
    }
    if (hasSelection)
    {
        auto [lo, hi] = ordered(selA, selB);
        wireAabb(ctx, glm::vec3(lo) - 0.02f, glm::vec3(hi) + 1.02f, IM_COL32(250, 220, 90, 255), 2.5f);
        const glm::ivec3 e = hi - lo + 1;
        label(ctx, glm::vec3(hi) + glm::vec3(1.1f, 1.0f, 0.0f), IM_COL32(250, 220, 90, 255), std::format("{} x {} x {}", e.x, e.y, e.z).c_str());
    }

    // The cursor.
    m_pick = {};
    if (ctx.viewportMouse && ctx.camera)
    {
        const client::Ray ray = ctx.camera->ray(ctx.view.mouse, ctx.view.size);
        m_pick = edit::pickStamp(s, ray.origin, ray.dir, minLayer(), maxLayer());
    }
    const bool alt = ImGui::GetIO().KeyAlt;
    if (pasting)
    {
        const glm::ivec3 at = m_pick.hit ? m_pick.place() : glm::ivec3(0);
        if (m_pick.hit)
        {
            wireAabb(ctx, glm::vec3(at), glm::vec3(at + clipboard.size), IM_COL32(240, 120, 255, 255), 2.0f);
            label(ctx, glm::vec3(at) + glm::vec3(0.0f, static_cast<float>(clipboard.size.y) + 0.3f, 0.0f), IM_COL32(240, 120, 255, 255),
                "paste: click to place, R turns, Esc cancels");
            if (ctx.view.mouseClicked && !alt)
            {
                doc.paste(clipboard, at);
                if (!ImGui::GetIO().KeyShift) pasting = false; // Shift: keep stamping
            }
        }
        return;
    }

    // 3D Transform Gizmo & direct picking when in Decor or VFX mode.
    if (mode == StampMode::Decor || mode == StampMode::Vfx)
    {
        bool gizmoConsumed = false;
        if (ctx.gizmo && !pasting)
        {
            GizmoMode gm = ctx.gizmo->mode;
            if (gm == GizmoMode::Bounds) gm = GizmoMode::Move;
            if (selectedDecor >= 0 && selectedDecor < static_cast<int>(s.meta.decorations.size()) && gm != GizmoMode::Select)
            {
                const auto& curD = s.meta.decorations[static_cast<size_t>(selectedDecor)];
                const glm::mat4 decW = decMats[static_cast<size_t>(selectedDecor)];
                if (selectedCollider >= 0 && selectedCollider < static_cast<int>(curD.colliders.size()))
                {
                    DecorationCollider col = curD.colliders[static_cast<size_t>(selectedCollider)];
                    const glm::vec3 dimScale = col.type == CollisionShapeType::Box ? col.size :
                        col.type == CollisionShapeType::Sphere                     ? glm::vec3(col.radius * 2.0f) :
                                                                                     glm::vec3(col.radius * 2.0f, col.height, col.radius * 2.0f);
                    glm::mat4 world = decW * colliderLocalMatrix(col);
                    if (gm == GizmoMode::Scale) world = world * glm::scale(glm::mat4(1.0f), dimScale);
                    const GizmoResult gr = ctx.gizmo->manipulate(ctx.view, world, gm);
                    gizmoConsumed = gr.hovered || gr.active;
                    if (gr.changed)
                    {
                        StampDecoration d = curD;
                        const glm::mat4 newLocal = glm::inverse(decW) * world;
                        if (gm == GizmoMode::Scale)
                        {
                            const float sx = std::max(0.05f, glm::length(glm::vec3(newLocal[0])));
                            const float sy = std::max(0.05f, glm::length(glm::vec3(newLocal[1])));
                            const float sz = std::max(0.05f, glm::length(glm::vec3(newLocal[2])));
                            if (col.type == CollisionShapeType::Box) col.size = {sx, sy, sz};
                            else if (col.type == CollisionShapeType::Sphere) col.radius = std::max(0.05f, (sx + sy + sz) / 6.0f);
                            else
                            {
                                col.radius = std::max(0.05f, std::max(sx, sz) * 0.5f);
                                col.height = std::max(0.05f, sy);
                            }
                        }
                        else
                        {
                            float dummyScale = 1.0f;
                            decomposeDecorationMatrix(newLocal, col.offset, col.yaw, col.pitch, col.roll, dummyScale);
                            if (col.type == CollisionShapeType::Sphere) col.yaw = col.pitch = col.roll = 0.0f;
                        }
                        d.colliders[static_cast<size_t>(selectedCollider)] = col;
                        doc.setDecoration(static_cast<size_t>(selectedDecor), d, kKeyDecor + 0xA000 + static_cast<u64>(selectedDecor) * 64 + static_cast<u64>(selectedCollider));
                    }
                    if (gr.released) doc.breakMerge();
                }
                else
                {
                    glm::mat4 world = decW;
                    const GizmoResult gr = ctx.gizmo->manipulate(ctx.view, world, gm);
                    gizmoConsumed = gr.hovered || gr.active;
                    if (gr.changed)
                    {
                        StampDecoration d = curD;
                        const glm::mat4 parentW = (d.parent >= 0 && static_cast<size_t>(d.parent) < decMats.size()) ? decMats[static_cast<size_t>(d.parent)] : glm::mat4(1.0f);
                        const glm::mat4 newLocal = glm::inverse(parentW) * world;
                        decomposeDecorationMatrix(newLocal, d.pos, d.yaw, d.pitch, d.roll, d.scale);
                        if (d.parent < 0) d.pos = glm::clamp(d.pos, glm::vec3(0.0f), glm::vec3(size));
                        doc.setDecoration(static_cast<size_t>(selectedDecor), d, kKeyDecor + 0x9000 + static_cast<u64>(selectedDecor));
                    }
                    if (gr.released) doc.breakMerge();
                }
            }
            else if (selectedVfx >= 0 && selectedVfx < static_cast<int>(s.meta.vfx.size()) &&
                (gm == GizmoMode::Move || gm == GizmoMode::Rotate))
            {
                const StampVfx& curV = s.meta.vfx[static_cast<size_t>(selectedVfx)];
                glm::mat4 world = evaluateStampVfx(curV, decMats);
                const GizmoResult gr = ctx.gizmo->manipulate(ctx.view, world, gm);
                gizmoConsumed = gr.hovered || gr.active;
                if (gr.changed)
                {
                    StampVfx v = curV;
                    const glm::mat4 parentW = (v.parent >= 0 && static_cast<size_t>(v.parent) < decMats.size()) ? decMats[static_cast<size_t>(v.parent)] : glm::mat4(1.0f);
                    const glm::mat4 newLocal = glm::inverse(parentW) * world;
                    float dp = 0.0f, dr = 0.0f, ds = 1.0f;
                    decomposeDecorationMatrix(newLocal, v.pos, v.yaw, dp, dr, ds);
                    if (v.parent < 0) v.pos = glm::clamp(v.pos, glm::vec3(0.0f), glm::vec3(size));
                    doc.setVfx(static_cast<size_t>(selectedVfx), v, kKeyVfx + 0x9000 + static_cast<u64>(selectedVfx));
                }
                if (gr.released) doc.breakMerge();
            }
            else ctx.gizmo->cancel();
        }
        if (ctx.view.mouseClicked && !alt && !gizmoConsumed && ctx.viewportMouse && ctx.camera)
        {
            const client::Ray ray = ctx.camera->ray(ctx.view.mouse, ctx.view.size);
            const bool wantPlace = decorPlaceMode || ImGui::GetIO().KeyShift;
            glm::vec3 decorHitPos(0.0f);
            const int hitDec = pickDecoration(ray, decMats, &decorHitPos);
            const int hitVfx = pickVfx(ray, decMats);
            auto snap = [&](float v)
            { return decorSnap > 0.0f ? std::round(v / decorSnap) * decorSnap : v; };

            if (!wantPlace)
            {
                if (mode == StampMode::Vfx && hitVfx >= 0)
                {
                    selectedVfx = hitVfx;
                    selectedDecor = -1;
                    selectedCollider = -1;
                }
                else if (hitDec >= 0)
                {
                    if (selectedDecor != hitDec) selectedCollider = -1;
                    selectedDecor = hitDec;
                    selectedVfx = -1;
                }
                else if (hitVfx >= 0)
                {
                    selectedVfx = hitVfx;
                    selectedDecor = -1;
                    selectedCollider = -1;
                }
                else
                {
                    selectedDecor = -1;
                    selectedVfx = -1;
                    selectedCollider = -1;
                }
            }
            else if (mode == StampMode::Decor && newDecorModel[0])
            {
                StampDecoration d;
                d.model = newDecorModel;
                d.yaw = decorYaw;
                if (hitDec >= 0)
                {
                    // Smart parent placement: clicking on an existing prop places the new one on its surface as a child!
                    d.parent = hitDec;
                    const glm::vec3 localHit = glm::vec3(glm::inverse(decMats[static_cast<size_t>(hitDec)]) * glm::vec4(decorHitPos, 1.0f));
                    d.pos = {snap(localHit.x), localHit.y, snap(localHit.z)};
                }
                else if (m_pick.hit)
                {
                    const glm::ivec3 c = m_pick.place();
                    d.pos = glm::clamp(glm::vec3(snap(static_cast<float>(c.x) + 0.5f), static_cast<float>(c.y), snap(static_cast<float>(c.z) + 0.5f)),
                        glm::vec3(0.0f), glm::vec3(size));
                }
                else return;
                if (doc.addDecoration(d))
                {
                    selectedDecor = static_cast<int>(doc.state().meta.decorations.size()) - 1;
                    selectedVfx = -1;
                }
            }
            else if (mode == StampMode::Vfx && newVfxEffect[0])
            {
                StampVfx v;
                v.effect = newVfxEffect;
                v.yaw = decorYaw;
                if (hitDec >= 0)
                {
                    v.parent = hitDec;
                    const glm::vec3 localHit = glm::vec3(glm::inverse(decMats[static_cast<size_t>(hitDec)]) * glm::vec4(decorHitPos, 1.0f));
                    v.pos = localHit;
                }
                else if (m_pick.hit)
                {
                    const glm::ivec3 c = m_pick.place();
                    v.pos = glm::clamp(glm::vec3(snap(static_cast<float>(c.x) + 0.5f), static_cast<float>(c.y) + 0.5f, snap(static_cast<float>(c.z) + 0.5f)),
                        glm::vec3(0.0f), glm::vec3(size));
                }
                else return;
                if (doc.addVfx(v))
                {
                    selectedVfx = static_cast<int>(doc.state().meta.vfx.size()) - 1;
                    selectedDecor = -1;
                }
            }
        }
        return;
    }

    const auto cell = cursorCell(m_pick);
    const bool dragBrush = mode == StampMode::Select || mode == StampMode::Zone ||
        ((mode == StampMode::Place || mode == StampMode::Erase || mode == StampMode::Paint) &&
            (brush == StampBrush::Line || brush == StampBrush::Box || brush == StampBrush::HollowBox));
    if (cell)
    {
        const glm::vec3 c = glm::vec3(*cell);
        wireAabb(ctx, c - 0.01f, c + 1.01f, modeColor(mode), 2.0f);
        if (mode == StampMode::Place && inkKind == StampInk::Block && isRampShape(ink().shape()))
        {
            const glm::vec2 u = uphill(orient);
            const glm::vec3 m = c + glm::vec3(0.5f, 1.02f, 0.5f);
            wireLine(ctx, m - glm::vec3(u.x, 0, u.y) * 0.4f, m + glm::vec3(u.x, 0, u.y) * 0.4f, IM_COL32(255, 255, 255, 255), 2.5f);
            label(ctx, m + glm::vec3(u.x, 0, u.y) * 0.5f, IM_COL32(255, 255, 255, 255), "up");
        }
        if (mode == StampMode::Place && inkKind == StampInk::Block && content->blockRegistry.render(ink().material()) == BlockRender::Model)
        {
            constexpr std::array<glm::vec2, 4> kFront = {glm::vec2(0, -1), glm::vec2(1, 0), glm::vec2(0, 1), glm::vec2(-1, 0)};
            const glm::vec2 u = kFront[static_cast<size_t>(orient)];
            const glm::vec3 m = c + glm::vec3(0.5f, 1.02f, 0.5f);
            wireLine(ctx, m, m + glm::vec3(u.x, 0, u.y) * 0.5f, IM_COL32(255, 255, 255, 255), 2.5f);
            label(ctx, m + glm::vec3(u.x, 0, u.y) * 0.6f, IM_COL32(255, 255, 255, 255), "front");
        }
        if (mode == StampMode::Door) label(ctx, c + glm::vec3(0.5f, 1.2f, 0.5f), modeColor(mode), std::format("door facing {}", kOrientNames[static_cast<size_t>(orient)]).c_str());
    }
    glm::ivec3& dragEnd = m_dragEnd;
    if (cell) dragEnd = *cell;

    if (ctx.view.mouseClicked && !alt && cell)
    {
        if (dragBrush)
        {
            m_dragging = true;
            m_dragStart = *cell;
            dragEnd = *cell;
        }
        else
        {
            static u64 strokes = 0;
            m_strokeKey = 0x5354524B00000000ull + ++strokes;
            applyClick(ctx, m_pick);
            m_lastStrokeCell = (brush == StampBrush::Voxel && (mode == StampMode::Erase || mode == StampMode::Paint)) ? cell : std::nullopt;
        }
    }
    const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    // Erasing uncovers the block behind, so a held button would drill straight through the stamp:
    // a plain click erases one block, and only Ctrl + moving the mouse keeps erasing. Painting
    // leaves the surface in place, so it strokes with the button alone.
    const ImGuiIO& io = ImGui::GetIO();
    const bool mouseMoved = io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f;
    const bool strokeOn = mode != StampMode::Erase || (io.KeyCtrl && mouseMoved);
    if (m_lastStrokeCell && down && strokeOn && cell && *cell != *m_lastStrokeCell)
    {
        applyClick(ctx, m_pick); // drag-erase / drag-paint: one undo step per stroke
        m_lastStrokeCell = cell;
    }
    if (m_dragging)
    {
        auto [lo, hi] = ordered(m_dragStart, dragEnd);
        if (mode == StampMode::Zone && lo.y == hi.y) hi.y = std::min(lo.y + 2, std::max(0, doc.size().y - 1));
        if (mode == StampMode::Select)
        {
            hasSelection = true;
            selA = m_dragStart;
            selB = dragEnd;
        }
        else if (brush == StampBrush::Line)
            wireLine(ctx, glm::vec3(m_dragStart) + 0.5f, glm::vec3(dragEnd) + 0.5f, modeColor(mode), 3.0f);
        else
        {
            wireAabb(ctx, glm::vec3(lo), glm::vec3(hi) + 1.0f, modeColor(mode), 2.5f);
            const glm::ivec3 e = hi - lo + 1;
            label(ctx, glm::vec3(hi) + glm::vec3(1.1f, 1.0f, 0.0f), modeColor(mode), std::format("{} x {} x {}", e.x, e.y, e.z).c_str());
        }
    }
    if (!down)
    {
        if (m_dragging && mode != StampMode::Select) applyDrag(m_dragStart, dragEnd);
        if (m_dragging && mode == StampMode::Select) m_focusSelected = true;
        m_dragging = false;
        if (m_lastStrokeCell) doc.breakMerge();
        m_lastStrokeCell.reset();
    }
}

void StampTool::sceneReset()
{
    m_scene.forget();
    m_previewShown = 0;
}

void StampTool::buildScene(EditorContext& ctx, client::FrameView& view)
{
    if (!ctx.renderer) return;
    client::Renderer& r = *ctx.renderer;
    const BlockRegistry& blocks = content->blockRegistry;
    if (m_previewOn && m_preview.ready())
    {
        if (m_previewShown != m_previewBuild)
        {
            m_scene.showChunks(m_preview.sampler(), m_preview.chunks(), r, blocks);
            m_previewShown = m_previewBuild;
        }
    }
    else
    {
        if (m_previewShown != 0)
        {
            m_scene.clear(r);
            m_previewShown = 0;
        }
        const edit::StampVoxelSampler sampler(doc.state(), minLayer(), maxLayer());
        m_scene.update(sampler, doc.state(), doc.revision(), minLayer(), maxLayer(), r, blocks);
    }
    m_scene.appendLights(blocks, view.cameraPos, view.time, view.lights);
    if (ctx.assets)
    {
        if (!m_models) m_models = std::make_unique<model::ModelLibrary>(ctx.assets->vfs);
        m_modelDraw.clear();
        m_scene.appendModels(blocks, *m_models, ctx.textures ? &ctx.textures->atlas : nullptr, m_modelDraw);
        if (!m_previewOn)
        {
            const model::ModelAtlas* atlas = ctx.textures ? &ctx.textures->atlas : nullptr;
            auto rest = [&](const model::Model& m) -> const std::vector<glm::mat4>&
            {
                auto [it, fresh] = m_decorRest.try_emplace(&m);
                if (fresh) model::evaluate(m, nullptr, it->second);
                return it->second;
            };
            const auto& decs = doc.state().meta.decorations;
            const auto decMats = evaluateDecorations(decs);
            for (size_t i = 0; i < decs.size(); ++i)
            {
                const auto& d = decs[i];
                const model::Model* m = m_models->model(d.model);
                if (!m || m_modelDraw.draws.size() + m->nodes.size() + 64 > client::kMaxModelInstances) continue;
                const glm::mat4& world = decMats[i];
                model::appendModel(m_modelDraw, *m, rest(*m), world, m->slotColors, atlas, d.tint);
                if (d.light && view.lights.size() < client::kMaxPointLights)
                {
                    const glm::vec3 lp = glm::vec3(world * glm::vec4(d.light->offset, 1.0f));
                    client::GpuPointLight g{};
                    g.posRadius[0] = lp.x;
                    g.posRadius[1] = lp.y;
                    g.posRadius[2] = lp.z;
                    g.posRadius[3] = d.light->radius;
                    g.colorIntensity[0] = static_cast<float>((d.light->color >> 24) & 0xFFu) / 255.0f;
                    g.colorIntensity[1] = static_cast<float>((d.light->color >> 16) & 0xFFu) / 255.0f;
                    g.colorIntensity[2] = static_cast<float>((d.light->color >> 8) & 0xFFu) / 255.0f;
                    g.colorIntensity[3] = d.light->intensity;
                    view.lights.push_back(g);
                }
            }
            if (previewVfx)
            {
                refreshVfxPreview(ctx);
                m_vfx.update(std::min(ImGui::GetIO().DeltaTime, 0.05f), view.cameraPos);
                m_vfx.build(m_particleDraw, view.cameraPos);
                view.particles = &m_particleDraw;
                m_vfxLights.clear();
                m_vfx.lights(m_vfxLights, view.cameraPos);
                for (const auto& l : m_vfxLights)
                {
                    if (view.lights.size() >= client::kMaxPointLights) break;
                    client::GpuPointLight g{};
                    g.posRadius[0] = l.pos.x;
                    g.posRadius[1] = l.pos.y;
                    g.posRadius[2] = l.pos.z;
                    g.posRadius[3] = l.radius;
                    g.colorIntensity[0] = l.color.r;
                    g.colorIntensity[1] = l.color.g;
                    g.colorIntensity[2] = l.color.b;
                    g.colorIntensity[3] = l.intensity;
                    view.lights.push_back(g);
                }
            }
        }
        if (!m_modelDraw.draws.empty()) view.models = &m_modelDraw;
    }
}

void StampTool::refreshVfxPreview(EditorContext& ctx)
{
    if (!ctx.assets) return;
    if (!m_vfxAtlasLoaded)
    {
        m_vfxAtlasLoaded = true;
        std::vector<std::string> errs;
        m_vfxDefs = std::make_shared<vfx::VfxDefs>(vfx::loadVfxDefs(ctx.assets->vfs, errs));
        m_vfx.setDefs(m_vfxDefs);
        if (auto atlas = vfx::buildParticleAtlas(ctx.assets->vfs, 2048); atlas && ctx.renderer)
        {
            ctx.renderer->setParticleAtlas(*atlas);
            m_vfx.setSprites(atlas->rects);
        }
        m_vfxNames.clear();
        for (const auto& [name, _] : m_vfxDefs->effects) m_vfxNames.push_back(name);
        std::sort(m_vfxNames.begin(), m_vfxNames.end());
    }
    if (m_vfxSyncRevision == doc.revision()) return;
    m_vfxSyncRevision = doc.revision();
    m_vfx.clear();
    if (!m_vfxDefs) return;
    auto spawn = [&](std::string_view name, glm::vec3 pos, float yawDeg, u32 tintRgba, float radius)
    {
        const vfx::EffectDef* fx = m_vfxDefs->effect(name);
        if (!fx) return;
        const float rad = -glm::radians(yawDeg);
        const glm::vec3 dir{std::sin(-rad), 0.0f, -std::cos(-rad)};
        m_vfx.play(*fx, {.pos = pos, .dir = dir, .tint = vfx::linearFromSrgb(tintRgba), .radius = radius});
    };
    const auto& decs = doc.state().meta.decorations;
    const auto decMats = evaluateDecorations(decs);
    for (const auto& v : doc.state().meta.vfx)
    {
        const glm::mat4 wm = evaluateStampVfx(v, decMats);
        glm::vec3 wp;
        float wyaw = 0.0f, wpitch = 0.0f, wroll = 0.0f, wscale = 1.0f;
        decomposeDecorationMatrix(wm, wp, wyaw, wpitch, wroll, wscale);
        spawn(v.effect, wp, wyaw, v.tint, v.radius * wscale);
    }
    for (size_t i = 0; i < decs.size(); ++i)
    {
        const auto& d = decs[i];
        if (d.vfx.empty()) continue;
        const glm::mat4& world = decMats[i];
        glm::vec3 pos = glm::vec3(world[3]);
        float wyaw = 0.0f, wpitch = 0.0f, wroll = 0.0f, wscale = 1.0f;
        decomposeDecorationMatrix(world, pos, wyaw, wpitch, wroll, wscale);
        bool usedSocket = false;
        if (!d.vfxSocket.empty() && m_models)
        {
            if (const model::Model* m = m_models->model(d.model))
            {
                if (const model::Socket* sock = m->findSocket(d.vfxSocket))
                {
                    auto [it, fresh] = m_decorRest.try_emplace(m);
                    if (fresh) model::evaluate(*m, nullptr, it->second);
                    pos = glm::vec3((world * model::socketMatrix(*sock, it->second))[3]);
                    usedSocket = true;
                }
            }
        }
        if (!usedSocket) pos = glm::vec3(world * glm::vec4(d.vfxOffset, 1.0f));
        spawn(d.vfx, pos, wyaw, d.tint, wscale);
    }
    if (content)
    {
        for (const auto& [_, list] : m_scene.particles())
        {
            for (const MeshParticle& p : list)
            {
                const BlockDef& def = content->blockRegistry.def(p.material);
                if (!def.particles) continue;
                const vfx::EffectDef* fx = m_vfxDefs->effect(def.particles->effect);
                if (!fx) continue;
                const glm::vec3 tint = def.light ? glm::vec3(def.light->color[0], def.light->color[1], def.light->color[2]) : glm::vec3(1.0f);
                m_vfx.play(*fx, {.pos = p.position, .tint = tint});
            }
        }
    }
}

// ---- panels ------------------------------------------------------------------------------------

void StampTool::drawPanels(EditorContext& ctx)
{
    cutLayer = std::clamp(cutLayer, 0, std::max(0, doc.size().y - 1));
    drawRegion(ctx);
    drawSettings(ctx);
    drawSelectedBlock(ctx);
    drawMarkers(ctx);
    drawZones(ctx);
    drawDecorAndVfx(ctx);
    drawProblems(ctx);
    drawPreview(ctx);
}

namespace
{

void drawStampModeIcon(ImDrawList* dl, ImVec2 p0, ImVec2 p1, StampMode m, ImU32 col)
{
    const float cx = (p0.x + p1.x) * 0.5f;
    const float cy = (p0.y + p1.y) * 0.5f;
    const float r = (p1.x - p0.x) * 0.34f;
    auto pt = [&](float x, float y)
    { return ImVec2(cx + x * r, cy + y * r); };

    switch (m)
    {
        case StampMode::Place:
        {
            const ImVec2 hex[6] = {pt(0.0f, -0.95f), pt(0.82f, -0.47f), pt(0.82f, 0.47f), pt(0.0f, 0.95f), pt(-0.82f, 0.47f), pt(-0.82f, -0.47f)};
            dl->AddPolyline(hex, 6, col, ImDrawFlags_Closed, 1.5f);
            const ImVec2 c = pt(0.0f, 0.0f);
            dl->AddLine(c, hex[1], col, 1.4f);
            dl->AddLine(c, hex[3], col, 1.4f);
            dl->AddLine(c, hex[5], col, 1.4f);
            break;
        }
        case StampMode::Erase:
        {
            const ImVec2 body[4] = {pt(-0.75f, 0.25f), pt(0.15f, -0.70f), pt(0.80f, -0.05f), pt(-0.10f, 0.85f)};
            dl->AddPolyline(body, 4, col, ImDrawFlags_Closed, 1.5f);
            dl->AddLine(pt(-0.30f, -0.22f), pt(0.35f, 0.42f), col, 1.4f);
            dl->AddLine(pt(-0.80f, 0.85f), pt(0.65f, 0.85f), col, 1.4f);
            break;
        }
        case StampMode::Paint:
        {
            const ImVec2 head[4] = {pt(-0.05f, -0.30f), pt(0.55f, -0.90f), pt(0.90f, -0.55f), pt(0.30f, 0.05f)};
            dl->AddConvexPolyFilled(head, 4, col);
            dl->AddLine(pt(0.12f, -0.12f), pt(-0.72f, 0.72f), col, 2.4f);
            dl->AddLine(pt(-0.15f, -0.38f), pt(0.38f, 0.15f), col, 1.4f);
            break;
        }
        case StampMode::Pick:
        {
            dl->AddLine(pt(-0.75f, 0.75f), pt(0.25f, -0.25f), col, 1.8f);
            dl->AddLine(pt(0.05f, -0.45f), pt(0.45f, -0.05f), col, 1.8f);
            dl->AddCircleFilled(pt(0.55f, -0.55f), r * 0.30f, col);
            break;
        }
        case StampMode::Select:
        {
            const float o = 0.80f, l = 0.38f;
            dl->AddLine(pt(-o, -o), pt(-o + l, -o), col, 1.6f);
            dl->AddLine(pt(-o, -o), pt(-o, -o + l), col, 1.6f);
            dl->AddLine(pt(o, -o), pt(o - l, -o), col, 1.6f);
            dl->AddLine(pt(o, -o), pt(o, -o + l), col, 1.6f);
            dl->AddLine(pt(o, o), pt(o - l, o), col, 1.6f);
            dl->AddLine(pt(o, o), pt(o, o - l), col, 1.6f);
            dl->AddLine(pt(-o, o), pt(-o + l, o), col, 1.6f);
            dl->AddLine(pt(-o, o), pt(-o, o - l), col, 1.6f);
            break;
        }
        case StampMode::Marker:
        {
            dl->AddCircle(pt(0.0f, -0.32f), r * 0.42f, col, 16, 1.6f);
            const ImVec2 tip[3] = {pt(-0.36f, -0.10f), pt(0.0f, 0.90f), pt(0.36f, -0.10f)};
            dl->AddPolyline(tip, 3, col, ImDrawFlags_None, 1.6f);
            break;
        }
        case StampMode::Zone:
        {
            dl->AddRect(pt(-0.78f, -0.64f), pt(0.78f, 0.64f), col, 2.0f, 0, 1.6f);
            dl->AddRectFilled(pt(-0.56f, -0.42f), pt(0.56f, 0.42f), (col & 0x00FFFFFFu) | 0x55000000u, 1.0f);
            break;
        }
        case StampMode::Door:
        {
            const ImVec2 frame[4] = {pt(-0.58f, 0.88f), pt(-0.58f, -0.85f), pt(0.58f, -0.85f), pt(0.58f, 0.88f)};
            dl->AddPolyline(frame, 4, col, ImDrawFlags_None, 1.6f);
            dl->AddRect(pt(-0.36f, -0.62f), pt(0.36f, 0.88f), col, 0.0f, 0, 1.2f);
            dl->AddCircleFilled(pt(0.18f, 0.12f), r * 0.12f, col);
            break;
        }
        case StampMode::Anchor:
        {
            dl->AddCircle(pt(0.0f, -0.62f), r * 0.22f, col, 12, 1.5f);
            dl->AddLine(pt(0.0f, -0.40f), pt(0.0f, 0.78f), col, 1.6f);
            dl->AddLine(pt(-0.46f, -0.18f), pt(0.46f, -0.18f), col, 1.6f);
            const ImVec2 arc[3] = {pt(-0.72f, 0.24f), pt(0.0f, 0.82f), pt(0.72f, 0.24f)};
            dl->AddPolyline(arc, 3, col, ImDrawFlags_None, 1.6f);
            break;
        }
        case StampMode::Decor:
        {
            const ImVec2 top[3] = {pt(0.0f, -0.92f), pt(0.55f, -0.12f), pt(-0.55f, -0.12f)};
            const ImVec2 bot[3] = {pt(0.0f, -0.45f), pt(0.78f, 0.45f), pt(-0.78f, 0.45f)};
            dl->AddTriangleFilled(top[0], top[1], top[2], col);
            dl->AddTriangleFilled(bot[0], bot[1], bot[2], col);
            dl->AddRectFilled(pt(-0.16f, 0.45f), pt(0.16f, 0.88f), col);
            break;
        }
        case StampMode::Vfx:
        {
            const ImVec2 star[8] = {pt(0.0f, -0.92f), pt(0.22f, -0.22f), pt(0.92f, 0.0f), pt(0.22f, 0.22f), pt(0.0f, 0.92f),
                pt(-0.22f, 0.22f), pt(-0.92f, 0.0f), pt(-0.22f, -0.22f)};
            dl->AddPolyline(star, 8, col, ImDrawFlags_Closed, 1.5f);
            dl->AddCircleFilled(pt(0.62f, -0.62f), r * 0.14f, col);
            break;
        }
    }
}

void drawStampBrushIcon(ImDrawList* dl, ImVec2 p0, ImVec2 p1, StampBrush b, ImU32 col)
{
    const float cx = (p0.x + p1.x) * 0.5f;
    const float cy = (p0.y + p1.y) * 0.5f;
    const float r = (p1.x - p0.x) * 0.34f;
    auto pt = [&](float x, float y)
    { return ImVec2(cx + x * r, cy + y * r); };

    switch (b)
    {
        case StampBrush::Voxel: dl->AddRectFilled(pt(-0.45f, -0.45f), pt(0.45f, 0.45f), col, 1.5f); break;
        case StampBrush::Line:
            dl->AddLine(pt(-0.68f, 0.68f), pt(0.68f, -0.68f), col, 1.8f);
            dl->AddCircleFilled(pt(-0.68f, 0.68f), r * 0.20f, col);
            dl->AddCircleFilled(pt(0.68f, -0.68f), r * 0.20f, col);
            break;
        case StampBrush::Box: dl->AddRectFilled(pt(-0.74f, -0.62f), pt(0.74f, 0.62f), col, 1.5f); break;
        case StampBrush::HollowBox:
            dl->AddRect(pt(-0.74f, -0.62f), pt(0.74f, 0.62f), col, 1.0f, 0, 1.8f);
            dl->AddRect(pt(-0.34f, -0.26f), pt(0.34f, 0.26f), col, 0.0f, 0, 1.2f);
            break;
        case StampBrush::Flood:
        {
            const ImVec2 bucket[4] = {pt(-0.75f, 0.05f), pt(-0.05f, -0.65f), pt(0.55f, -0.05f), pt(-0.15f, 0.65f)};
            dl->AddPolyline(bucket, 4, col, ImDrawFlags_Closed, 1.5f);
            dl->AddCircleFilled(pt(0.62f, 0.55f), r * 0.22f, col);
            break;
        }
    }
}

void drawShapeIcon(ImDrawList* dl, ImVec2 p0, ImVec2 p1, VoxelShape s, ImU32 col)
{
    const float cx = (p0.x + p1.x) * 0.5f;
    const float cy = (p0.y + p1.y) * 0.5f;
    const float r = (p1.x - p0.x) * 0.34f;
    auto pt = [&](float x, float y)
    { return ImVec2(cx + x * r, cy + y * r); };

    switch (s)
    {
        case VoxelShape::Full: dl->AddRectFilled(pt(-0.70f, -0.70f), pt(0.70f, 0.70f), col, 1.0f); break;
        case VoxelShape::Partial:
            dl->AddRect(pt(-0.70f, -0.70f), pt(0.70f, 0.70f), (col & 0x00FFFFFF) | 0x55000000, 1.0f, 0, 1.0f);
            dl->AddRectFilled(pt(-0.70f, 0.05f), pt(0.70f, 0.70f), col, 1.0f);
            break;
        case VoxelShape::Ramp: dl->AddTriangleFilled(pt(-0.72f, 0.70f), pt(0.72f, 0.70f), pt(0.72f, -0.70f), col); break;
        case VoxelShape::InnerCorner:
        {
            const ImVec2 p[6] = {pt(-0.72f, -0.72f), pt(0.0f, -0.72f), pt(0.0f, 0.0f), pt(0.72f, 0.0f), pt(0.72f, 0.72f), pt(-0.72f, 0.72f)};
            dl->AddPolyline(p, 6, col, ImDrawFlags_Closed, 1.6f);
            dl->AddRectFilled(pt(-0.72f, 0.0f), pt(0.72f, 0.72f), col);
            dl->AddRectFilled(pt(-0.72f, -0.72f), pt(0.0f, 0.0f), col);
            break;
        }
        case VoxelShape::OuterCorner: dl->AddTriangleFilled(pt(-0.72f, 0.72f), pt(0.72f, 0.72f), pt(0.0f, -0.55f), col); break;
    }
}

bool iconButton(const char* id, float size, bool active, bool disabled, const char* tooltip, const std::function<void(ImDrawList*, ImVec2, ImVec2, ImU32)>& drawIcon)
{
    if (active)
    {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.24f, 0.50f, 0.84f, 0.96f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.30f, 0.57f, 0.92f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.20f, 0.44f, 0.76f, 1.0f));
    }
    else
    {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.20f, 0.24f, 0.90f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.26f, 0.30f, 0.36f, 0.96f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.22f, 0.26f, 0.32f, 1.0f));
    }
    const bool pressed = ImGui::Button(id, ImVec2(size, size));
    ImGui::PopStyleColor(3);
    const ImVec2 p0 = ImGui::GetItemRectMin();
    const ImVec2 p1 = ImGui::GetItemRectMax();
    const ImU32 iconCol = disabled ? IM_COL32(235, 240, 248, 85) : IM_COL32(238, 243, 250, 245);
    drawIcon(ImGui::GetWindowDrawList(), p0, p1, iconCol);
    if (tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tooltip);
    return pressed;
}

bool pillButton(const char* label, bool active, const char* tooltip = nullptr)
{
    if (active)
    {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.24f, 0.50f, 0.84f, 0.96f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.30f, 0.57f, 0.92f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.20f, 0.44f, 0.76f, 1.0f));
    }
    else
    {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.20f, 0.24f, 0.90f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.26f, 0.30f, 0.36f, 0.96f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.22f, 0.26f, 0.32f, 1.0f));
    }
    const bool pressed = ImGui::Button(label);
    ImGui::PopStyleColor(3);
    if (tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tooltip);
    return pressed;
}

bool drawSearchableBlockCombo(const char* comboId, const char* previewText, std::optional<MaterialId> selectedId,
    char* filterBuf, size_t filterSize, const GameContent& content, MaterialId& outMaterial)
{
    bool picked = false;
    if (ImGui::BeginCombo(comboId, previewText, ImGuiComboFlags_HeightLarge))
    {
        if (ImGui::IsWindowAppearing())
        {
            filterBuf[0] = '\0';
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##filter", "Search blocks...", filterBuf, filterSize);
        if (ImGui::BeginChild("##block_list", ImVec2(0, ImGui::GetTextLineHeightWithSpacing() * 12.0f)))
        {
            for (const auto& b : content.blocks)
            {
                if (b.id == 0) continue;
                if (!containsCaseInsensitive(b.name, filterBuf)) continue;
                ImGui::PushID(b.id);
                const u32 c = b.debugColor;
                ImGui::ColorButton("##c",
                    ImVec4(((c >> 24) & 0xFF) / 255.0f, ((c >> 16) & 0xFF) / 255.0f, ((c >> 8) & 0xFF) / 255.0f, 1.0f),
                    ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop, ImVec2(14, 14));
                ImGui::SameLine();
                if (ImGui::Selectable(b.name.c_str(), selectedId == b.id))
                {
                    outMaterial = b.id;
                    picked = true;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        ImGui::EndCombo();
    }
    return picked;
}

} // namespace

void StampTool::drawViewportToolbar(EditorContext& ctx)
{
    const glm::vec4 rect = (ctx.viewRect.z > 1.0f && ctx.viewRect.w > 1.0f) ? ctx.viewRect : glm::vec4(0.0f, 0.0f, ctx.view.size.x, ctx.view.size.y);
    ImGui::SetNextWindowPos(ImVec2(rect.x + rect.z * 0.5f, rect.y + 10.0f), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.86f);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoNav;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 4.0f));

    float subY = rect.y + 52.0f;
    if (ImGui::Begin("##stamp_viewport_toolbar", nullptr, flags))
    {
        ImGui::BeginDisabled(m_previewOn);
        struct ModeDef
        {
            const char* name;
            StampMode m;
            const char* tip;
        };
        constexpr std::array<ModeDef, 11> modes = {{
            {"Place", StampMode::Place, "Place (1)\nClick to place. Line and box brushes: drag from corner to corner. R turns ramps and model blocks."},
            {"Erase", StampMode::Erase, "Erase (2)\nClick a block to set it back to \"keep terrain\". Hold Ctrl and drag to erase a stroke."},
            {"Paint", StampMode::Paint, "Paint (3)\nChanges the block of existing cells and keeps their shapes."},
            {"Pick", StampMode::Pick, "Pick (4)\nClick a block to take its block, shape and orientation."},
            {"Select", StampMode::Select, "Select (5)\nDrag a box. Ctrl+C / Ctrl+X / Ctrl+V, Delete, or the Region panel."},
            {"Marker", StampMode::Marker, "Marker (6)\nClick to add a marker (Markers panel). Shift+click moves the selected one."},
            {"Zone", StampMode::Zone, "Zone (Z)\nDrag across a floor to define a 3D trigger zone (dungeon entry / exit waiting room)."},
            {"Door", StampMode::Door, "Door (7)\nDungeon rooms: click the bottom centre of a 3 x 3 opening; R sets the side it faces."},
            {"Anchor", StampMode::Anchor, "Anchor (8)\nClick the cell that sits on the terrain surface."},
            {"Decor", StampMode::Decor, "Decor (9)\nClick a prop to select & transform with the 3D Gizmo (Q/W/E/R). Shift+click places a new prop."},
            {"VFX", StampMode::Vfx, "VFX (0)\nClick a VFX emitter to select & move with the 3D Gizmo (W/E). Shift+click places a new emitter."},
        }};
        for (size_t i = 0; i < modes.size(); ++i)
        {
            if (i > 0) ImGui::SameLine();
            const StampMode m = modes[i].m;
            if (iconButton(std::format("##mode_{}", i).c_str(), 28.0f, mode == m, m_previewOn, modes[i].tip,
                    [m](ImDrawList* dl, ImVec2 p0, ImVec2 p1, ImU32 col)
            { drawStampModeIcon(dl, p0, p1, m, col); }))
                mode = m;
        }

        ImGui::SameLine();
        ImGui::TextDisabled("|");
        ImGui::SameLine();

        const bool usesBrush = mode == StampMode::Place || mode == StampMode::Erase || mode == StampMode::Paint;
        ImGui::BeginDisabled(!usesBrush);
        struct BrushDef
        {
            const char* name;
            StampBrush b;
            const char* tip;
        };
        constexpr std::array<BrushDef, 5> brushes = {{
            {"Voxel", StampBrush::Voxel, "Voxel brush\nPlace or edit a single cell"},
            {"Line", StampBrush::Line, "Line brush\nDrag a line between two cells"},
            {"Box", StampBrush::Box, "Box brush\nDrag a solid box"},
            {"HollowBox", StampBrush::HollowBox, "Hollow box brush\nDrag a hollow box"},
            {"Flood", StampBrush::Flood, "Flood (layer) brush\nFill connected cells on the active layer"},
        }};
        for (size_t i = 0; i < brushes.size(); ++i)
        {
            if (i > 0) ImGui::SameLine();
            const StampBrush b = brushes[i].b;
            if (iconButton(std::format("##brush_{}", i).c_str(), 28.0f, brush == b, m_previewOn || !usesBrush, brushes[i].tip,
                    [b](ImDrawList* dl, ImVec2 p0, ImVec2 p1, ImU32 col)
            { drawStampBrushIcon(dl, p0, p1, b, col); }))
                brush = b;
        }
        ImGui::EndDisabled();
        ImGui::EndDisabled();

        ImGui::SameLine();
        ImGui::TextDisabled("|");
        ImGui::SameLine();

        const i32 top = std::max(0, doc.size().y - 1);
        cutLayer = std::clamp(cutLayer, 0, top);
        ImGui::SetNextItemWidth(88.0f);
        ImGui::SliderInt("##cut_layer", &cutLayer, 0, top, std::format("Layer {}/{}", cutLayer, top).c_str());
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("Top visible layer (PgUp / PgDn)");

        ImGui::SameLine();
        if (pillButton("Solo##layer_solo", solo, "Solo: show only the active layer")) solo = !solo;

        ImGui::SameLine();
        if (pillButton("Cells##layer_cells", showLayerCells, "Show the active layer's cell grid (orange = carved air)"))
            showLayerCells = !showLayerCells;

        ImGui::SameLine();
        if (pillButton("All##layer_all", false, "Show all layers"))
        {
            cutLayer = top;
            solo = false;
        }

        subY = ImGui::GetWindowPos().y + ImGui::GetWindowSize().y + 6.0f;
    }
    ImGui::End();
    ImGui::PopStyleVar(5);

    if (!m_previewOn && !pasting)
    {
        if (mode == StampMode::Place || mode == StampMode::Paint) drawBlocksSubToolbar(ctx, subY);
        else if (mode == StampMode::Decor || mode == StampMode::Vfx) drawDecorGizmoBar(ctx, subY);
    }
}

void StampTool::drawBlocksSubToolbar(EditorContext& ctx, float topY)
{
    const glm::vec4 rect = (ctx.viewRect.z > 1.0f && ctx.viewRect.w > 1.0f) ? ctx.viewRect : glm::vec4(0.0f, 0.0f, ctx.view.size.x, ctx.view.size.y);
    ImGui::SetNextWindowPos(ImVec2(rect.x + rect.z * 0.5f, topY), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.86f);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoNav;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(7.0f, 4.0f));

    if (ImGui::Begin("##stamp_blocks_subtoolbar", nullptr, flags))
    {
        const auto& def = content->blockRegistry.def(block);
        const u32 bc = def.debugColor;
        const ImVec4 swatchCol(((bc >> 24) & 0xFF) / 255.0f, ((bc >> 16) & 0xFF) / 255.0f, ((bc >> 8) & 0xFF) / 255.0f, 1.0f);
        ImGui::ColorButton("##cur_block_col", swatchCol, ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop, ImVec2(18, 22));
        ImGui::SameLine();
        if (pillButton(std::format("{}##block_pick", def.name).c_str(), inkKind == StampInk::Block, "Choose block material"))
        {
            inkKind = StampInk::Block;
            ImGui::OpenPopup("##stamp_block_picker");
        }

        if (ImGui::BeginPopup("##stamp_block_picker"))
        {
            ImGui::SetNextItemWidth(220.0f);
            ImGui::InputTextWithHint("##filter", "Filter blocks...", m_blockFilter, sizeof(m_blockFilter));
            if (ImGui::BeginChild("##blocks", ImVec2(240, 320), ImGuiChildFlags_Borders))
            {
                for (const auto& b : content->blocks)
                {
                    if (b.id == 0) continue;
                    if (m_blockFilter[0] && b.name.find(m_blockFilter) == std::string::npos) continue;
                    ImGui::PushID(b.id);
                    const u32 c = b.debugColor;
                    ImGui::ColorButton("##c",
                        ImVec4(((c >> 24) & 0xFF) / 255.0f, ((c >> 16) & 0xFF) / 255.0f, ((c >> 8) & 0xFF) / 255.0f, 1.0f),
                        ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop, ImVec2(14, 14));
                    ImGui::SameLine();
                    if (ImGui::Selectable(b.name.c_str(), inkKind == StampInk::Block && block == b.id))
                    {
                        block = b.id;
                        inkKind = StampInk::Block;
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::PopID();
                }
            }
            ImGui::EndChild();
            ImGui::EndPopup();
        }

        if (mode == StampMode::Place)
        {
            ImGui::SameLine();
            if (pillButton("Air##ink_air", inkKind == StampInk::Air, "Carve empty air")) inkKind = StampInk::Air;
            ImGui::SameLine();
            if (pillButton("Keep##ink_keep", inkKind == StampInk::Keep, "Keep existing terrain")) inkKind = StampInk::Keep;

            ImGui::SameLine();
            ImGui::TextDisabled("|");
            ImGui::SameLine();

            const bool cube = def.render == BlockRender::Cube;
            struct ShapeDef
            {
                VoxelShape s;
                const char* tip;
                bool allowed;
            };
            const std::array<ShapeDef, 5> shapes = {{
                {VoxelShape::Full, "Full block", true},
                {VoxelShape::Partial, "Partial height block", cube && def.allowPartial},
                {VoxelShape::Ramp, "Ramp", cube && def.allowRamp},
                {VoxelShape::InnerCorner, "Inner corner ramp", cube && def.allowRamp},
                {VoxelShape::OuterCorner, "Outer corner ramp", cube && def.allowRamp},
            }};
            for (size_t i = 0; i < shapes.size(); ++i)
            {
                if (i > 0) ImGui::SameLine();
                const auto& sh = shapes[i];
                ImGui::BeginDisabled(!sh.allowed);
                if (iconButton(std::format("##shape_{}", i).c_str(), 24.0f, shape == sh.s, !sh.allowed, sh.tip,
                        [s = sh.s](ImDrawList* dl, ImVec2 p0, ImVec2 p1, ImU32 col)
                { drawShapeIcon(dl, p0, p1, s, col); }))
                    shape = sh.s;
                ImGui::EndDisabled();
            }

            if (shape == VoxelShape::Partial && cube && def.allowPartial)
            {
                ImGui::SameLine();
                ImGui::TextDisabled("|");
                constexpr std::array<std::pair<const char*, HeightLevel>, 3> hs = {{{"25%", HeightLevel::Quarter}, {"50%", HeightLevel::Half}, {"75%", HeightLevel::ThreeQuarter}}};
                for (const auto& [lbl, h] : hs)
                {
                    ImGui::SameLine();
                    if (pillButton(lbl, height == h, "Partial block height")) height = h;
                }
            }

            if (isRampShape(shape) || def.render == BlockRender::Model)
            {
                ImGui::SameLine();
                ImGui::TextDisabled("|");
                for (size_t i = 0; i < 4; ++i)
                {
                    ImGui::SameLine();
                    if (pillButton(kOrientNames[i], orient == static_cast<Orientation>(i), "Facing direction (R)"))
                        orient = static_cast<Orientation>(i);
                }
            }

            if (inkKind == StampInk::Block && ink().shape() != shape)
            {
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(1, 0.7f, 0.3f, 1), "(Full only)");
            }
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(5);
}

void StampTool::drawRegion(EditorContext& ctx)
{
    if (ImGui::Begin("Region"))
    {
        ImGui::BeginDisabled(m_previewOn);
        if (ImGui::Button("Select all"))
        {
            hasSelection = true;
            selA = glm::ivec3(0);
            selB = doc.size() - 1;
        }
        ImGui::SameLine();
        if (ImGui::Button("Select none")) hasSelection = false;
        if (hasSelection)
        {
            ImGui::InputInt3("From", &selA.x);
            ImGui::InputInt3("To", &selB.x);
            selA = glm::clamp(selA, glm::ivec3(0), doc.size() - 1);
            selB = glm::clamp(selB, glm::ivec3(0), doc.size() - 1);
            if (ImGui::Button("Copy")) clipboard = doc.copy(selA, selB);
            ImGui::SameLine();
            if (ImGui::Button("Cut")) doc.cut(selA, selB, clipboard);
            ImGui::SameLine();
            if (ImGui::Button("Clear (keep terrain)")) doc.fillBox(selA, selB, kStampKeepVoxel);
            if (ImGui::Button("Fill")) doc.fillBox(selA, selB, ink());
            ImGui::SameLine();
            if (ImGui::Button("Fill hollow")) doc.fillBox(selA, selB, ink(), true);
            ImGui::SameLine();
            if (ImGui::Button("Paint")) doc.paint(selA, selB, block);
            if (ImGui::Button("Turn right")) doc.transformRegion(selA, selB, 1);
            ImGui::SameLine();
            if (ImGui::Button("Turn left")) doc.transformRegion(selA, selB, 3);
            ImGui::SameLine();
            if (ImGui::Button("Mirror E-W")) doc.transformRegion(selA, selB, 0, 1);
            ImGui::SameLine();
            if (ImGui::Button("Mirror N-S")) doc.transformRegion(selA, selB, 0, 2);
        }
        else ImGui::TextDisabled("Drag in Select mode (5) to pick a region.");
        ImGui::SeparatorText("Clipboard");
        if (clipboard.empty()) ImGui::TextDisabled("empty");
        else
        {
            ImGui::Text("%d x %d x %d, %zu markers", clipboard.size.x, clipboard.size.y, clipboard.size.z, clipboard.markers.size());
            if (ImGui::Button("Paste (Ctrl+V)")) pasting = true;
            ImGui::SameLine();
            if (ImGui::Button("Turn")) clipboard = edit::rotateClipboard(clipboard, 1);
            ImGui::SameLine();
            if (ImGui::Button("Mirror E-W##clip")) clipboard = edit::mirrorClipboard(clipboard, true);
            ImGui::SameLine();
            if (ImGui::Button("Mirror N-S##clip")) clipboard = edit::mirrorClipboard(clipboard, false);
        }
        ImGui::SeparatorText("Replace material");
        const auto& fromDef = content->blockRegistry.def(m_replaceFrom);
        const auto& toDef = content->blockRegistry.def(m_replaceTo);
        ImGui::SetNextItemWidth(-1);
        drawSearchableBlockCombo("##replace_from", std::format("From: {}", fromDef.name).c_str(), m_replaceFrom,
            m_replaceFromFilter, sizeof(m_replaceFromFilter), *content, m_replaceFrom);
        ImGui::SetNextItemWidth(-1);
        drawSearchableBlockCombo("##replace_to", std::format("To: {}", toDef.name).c_str(), m_replaceTo,
            m_replaceToFilter, sizeof(m_replaceToFilter), *content, m_replaceTo);
        ImGui::BeginDisabled(m_replaceFrom == m_replaceTo);
        if (ImGui::Button("Replace all"))
        {
            size_t replaced = 0, skipped = 0;
            doc.replaceMaterial(m_replaceFrom, m_replaceTo, &replaced, &skipped);
            if (replaced > 0 && skipped > 0)
                ctx.status(std::format("Replaced {} {} block(s) with {}; {} skipped (shape not allowed)", replaced, fromDef.name, toDef.name, skipped));
            else if (replaced > 0)
                ctx.status(std::format("Replaced {} {} block(s) with {}", replaced, fromDef.name, toDef.name));
            else if (skipped > 0)
                ctx.status(std::format("0 replaced: {} {} block(s) have a shape {} doesn't allow", skipped, fromDef.name, toDef.name));
            else
                ctx.status(std::format("No {} blocks in this stamp", fromDef.name));
        }
        ImGui::EndDisabled();
        ImGui::EndDisabled();
    }
    ImGui::End();
}

void StampTool::drawSelectedBlock(EditorContext& ctx)
{
    if (m_focusSelected)
    {
        ImGui::SetNextWindowFocus();
        m_focusSelected = false;
    }
    if (ImGui::Begin("Block properties"))
    {
        if (!hasSelection)
        {
            ImGui::TextDisabled("Click a block in Select mode (5) to edit it, or drag to select several.");
            ImGui::End();
            return;
        }
        ImGui::BeginDisabled(m_previewOn);
        const auto [lo, hi] = std::pair{glm::min(selA, selB), glm::max(selA, selB)};
        const edit::BlockSummary sum = doc.summarize(lo, hi);
        if (lo == hi) ImGui::Text("Cell %d, %d, %d", lo.x, lo.y, lo.z);
        else ImGui::Text("%zu blocks in %d x %d x %d", sum.blocks, hi.x - lo.x + 1, hi.y - lo.y + 1, hi.z - lo.z + 1);
        if (sum.blocks == 0)
        {
            const Voxel v = doc.at(lo);
            ImGui::TextDisabled(lo == hi ? (v == kStampKeepVoxel ? "keep terrain" : "air") : "no blocks: only air and \"keep terrain\"");
            ImGui::EndDisabled();
            ImGui::End();
            return;
        }

        edit::BlockChange change;
        bool changed = false;
        const auto& blocks = content->blockRegistry;
        const auto* def = sum.material ? &blocks.def(*sum.material) : nullptr;

        // Block.
        ImGui::SetNextItemWidth(-1);
        MaterialId pickedMat = 0;
        if (drawSearchableBlockCombo("##block", def ? def->name.c_str() : "(mixed)", sum.material,
                m_selectedBlockFilter, sizeof(m_selectedBlockFilter), *content, pickedMat))
        {
            change.material = pickedMat;
            changed = true;
        }
        if (ImGui::Button("Use the Blocks panel's block")) change.material = block, changed = true;

        // Shape. Shapes a uniform block can't take are greyed; with mixed blocks each cell checks itself.
        ImGui::SeparatorText("Shape");
        const bool cube = !def || def->render == BlockRender::Cube;
        struct ShapeOption
        {
            const char* name;
            VoxelShape shape;
            bool allowed;
        };
        const std::array<ShapeOption, 5> shapeOptions = {{
            {"Full", VoxelShape::Full, true},
            {"Partial", VoxelShape::Partial, cube && (!def || def->allowPartial)},
            {"Ramp", VoxelShape::Ramp, cube && (!def || def->allowRamp)},
            {"Inner corner", VoxelShape::InnerCorner, cube && (!def || def->allowRamp)},
            {"Outer corner", VoxelShape::OuterCorner, cube && (!def || def->allowRamp)},
        }};
        const char* currentShape = "(mixed)";
        if (sum.shape)
        {
            for (const auto& opt : shapeOptions)
            {
                if (opt.shape == *sum.shape)
                {
                    currentShape = opt.name;
                    break;
                }
            }
        }
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##shape", currentShape))
        {
            for (const auto& opt : shapeOptions)
            {
                ImGui::BeginDisabled(!opt.allowed);
                if (ImGui::Selectable(opt.name, sum.shape == opt.shape))
                {
                    change.shape = opt.shape;
                    changed = true;
                }
                ImGui::EndDisabled();
            }
            ImGui::EndCombo();
        }

        // Height: full and partial blocks.
        if (!sum.shape || *sum.shape == VoxelShape::Full || *sum.shape == VoxelShape::Partial)
        {
            ImGui::SeparatorText("Height");
            const bool canPartial = cube && (!def || def->allowPartial);
            constexpr std::array<const char*, 4> kHeightLabels = {"25%", "50%", "75%", "100%"};
            int heightStep = sum.height ? std::clamp(static_cast<int>(*sum.height), 0, 3) : 3;
            const char* heightFmt = sum.height ? kHeightLabels[heightStep] : "(mixed)";
            ImGui::BeginDisabled(!canPartial);
            ImGui::SetNextItemWidth(-1);
            if (ImGui::SliderInt("##height", &heightStep, 0, 3, heightFmt, ImGuiSliderFlags_NoInput))
            {
                change.height = static_cast<HeightLevel>(std::clamp(heightStep, 0, 3));
                changed = true;
            }
            ImGui::EndDisabled();
            if (!canPartial) ImGui::TextDisabled("%s only comes in full blocks", def->name.c_str());
        }

        // Facing: ramps, corners and model blocks.
        if (!sum.shape || isRampShape(*sum.shape) || (def && def->render == BlockRender::Model))
        {
            ImGui::SeparatorText("Faces");
            for (size_t i = 0; i < 4; ++i)
            {
                if (i) ImGui::SameLine();
                if (ImGui::RadioButton(kOrientNames[i], sum.orient == static_cast<Orientation>(i))) change.orient = static_cast<Orientation>(i), changed = true;
            }
        }

        if (changed)
        {
            size_t skipped = 0;
            doc.changeBlocks(lo, hi, change, &skipped);
            if (skipped) ctx.status(std::format("{} block(s) don't allow that shape and were left as they were", skipped));
        }
        ImGui::EndDisabled();
    }
    ImGui::End();
}

void StampTool::drawSettings(EditorContext& ctx)
{
    if (ImGui::Begin("Stamp"))
    {
        ImGui::BeginDisabled(m_previewOn);
        StampMeta m = doc.state().meta;
        std::snprintf(m_idBuf, sizeof(m_idBuf), "%s", m.id.c_str());
        if (ImGui::InputText("Id", m_idBuf, sizeof(m_idBuf)))
        {
            m.id = m_idBuf;
            doc.setMeta(m, kKeyId);
        }
        breakWhenDone(doc);
        if (ImGui::BeginCombo("Type", m.type.c_str()))
        {
            for (const char* t : kStampTypes)
                if (ImGui::Selectable(t, m.type == t))
                {
                    m.type = t;
                    if (m.isDungeonRoom() && !m.room) m.room = RoomInfo{"combat", {}};
                    if (!m.isDungeonRoom()) m.room.reset();
                    if (m.isTownPart() && !m.town) m.town = TownPartInfo{"house", {}, {}, false};
                    if (!m.isTownPart()) m.town.reset();
                    doc.setMeta(m);
                }
            ImGui::EndCombo();
        }

        ImGui::SeparatorText("Size");
        const glm::ivec3 size = doc.size();
        ImGui::Text("%d x %d x %d (x, y, z)", size.x, size.y, size.z);
        ImGui::InputInt3("New size", &m_resize.x);
        ImGui::InputInt3("Shift contents", &m_shift.x);
        m_resize = glm::clamp(m_resize, glm::ivec3(1), glm::ivec3(edit::kMaxStampEdge));
        if (ImGui::Button("Resize") && doc.resize(m_resize, m_shift))
        {
            m_shift = glm::ivec3(0);
            cutLayer = doc.size().y - 1;
        }
        ImGui::SameLine();
        if (ImGui::Button("Reset##size")) m_resize = size, m_shift = glm::ivec3(0);
        const size_t cells = static_cast<size_t>(size.x) * static_cast<size_t>(size.y) * static_cast<size_t>(size.z);
        ImGui::TextDisabled("%zu cells: saves as %s", cells, cells > edit::kStampTextLayerLimit ? "JSON + a .bqstamp body" : "JSON text layers");

        ImGui::SeparatorText("Placement");
        m = doc.state().meta;
        if (ImGui::InputInt3("Anchor", &m.anchor.x)) doc.setMeta(m, kKeyAnchor);
        breakWhenDone(doc);
        ImGui::SameLine();
        if (ImGui::SmallButton("Pick##anchor")) mode = StampMode::Anchor;
        bool blendChanged = false;
        blendChanged |= ImGui::SliderInt("Foundation depth", &m.blend.foundationDepth, 0, 16);
        breakWhenDone(doc);
        blendChanged |= ImGui::SliderInt("Leveling radius", &m.blend.levelingRadius, 0, 16);
        breakWhenDone(doc);
        blendChanged |= ImGui::Checkbox("Blend with ramps", &m.blend.useRamps);
        if (ImGui::BeginCombo("Foundation block", m.blend.foundationBlock.empty() ? "(the stamp's bottom layer)" : m.blend.foundationBlock.c_str()))
        {
            if (ImGui::Selectable("(the stamp's bottom layer)", m.blend.foundationBlock.empty())) m.blend.foundationBlock.clear(), blendChanged = true;
            for (const auto& b : content->blocks)
                if (b.id != 0 && b.render == BlockRender::Cube && ImGui::Selectable(b.name.c_str(), m.blend.foundationBlock == b.name))
                    m.blend.foundationBlock = b.name, blendChanged = true;
            ImGui::EndCombo();
        }
        if (blendChanged) doc.setMeta(m, kKeyBlend);

        if (m.isTownPart() && m.town) drawTownPart(*content, doc, m);
        else if (!m.isDungeonRoom())
        {
            bool placeChanged = false;
            placeChanged |= ImGui::DragFloat("Weight", &m.placement.weight, 0.05f, 0.0f, 100.0f, "%.2f");
            breakWhenDone(doc);
            placeChanged |= ImGui::SliderInt("Max slope (m)", &m.placement.maxSlope, 0, 32);
            breakWhenDone(doc);
            placeChanged |= ImGui::Checkbox("Unique", &m.placement.unique);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Place this stamp at most once in the world.");
            placeChanged |= ImGui::DragFloat("Min distance (m)", &m.placement.minDistance, 5.0f, 0.0f, 5000.0f, "%.0f");
            breakWhenDone(doc);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Minimum centre-to-centre distance from any other POI (0 = no limit).");

            // Stamp tags (comma-separated)
            std::string tagsText;
            for (size_t i = 0; i < m.tags.size(); ++i)
            {
                if (i > 0) tagsText += ", ";
                tagsText += m.tags[i];
            }
            char tagsBuf[256];
            std::snprintf(tagsBuf, sizeof(tagsBuf), "%s", tagsText.c_str());
            if (ImGui::InputText("Tags", tagsBuf, sizeof(tagsBuf)))
            {
                m.tags.clear();
                std::string_view sv(tagsBuf);
                while (!sv.empty())
                {
                    const size_t comma = sv.find(',');
                    std::string_view tok = sv.substr(0, comma);
                    while (!tok.empty() && (tok.front() == ' ' || tok.front() == '\t')) tok.remove_prefix(1);
                    while (!tok.empty() && (tok.back() == ' ' || tok.back() == '\t')) tok.remove_suffix(1);
                    if (!tok.empty()) m.tags.emplace_back(tok);
                    if (comma == std::string_view::npos) break;
                    sv.remove_prefix(comma + 1);
                }
                placeChanged = true;
            }
            breakWhenDone(doc);

            // Minimum distance from specific tags
            if (ImGui::TreeNode("Min distance from tags"))
            {
                std::string toErase;
                for (auto& [tag, dist] : m.placement.minDistanceFromTags)
                {
                    ImGui::PushID(tag.c_str());
                    ImGui::SetNextItemWidth(100.0f);
                    placeChanged |= ImGui::DragFloat(tag.c_str(), &dist, 5.0f, 0.0f, 5000.0f, "%.0f m");
                    breakWhenDone(doc);
                    ImGui::SameLine();
                    if (ImGui::SmallButton("x")) toErase = tag;
                    ImGui::PopID();
                }
                if (!toErase.empty())
                {
                    m.placement.minDistanceFromTags.erase(toErase);
                    placeChanged = true;
                }
                static char newRuleTag[64] = "";
                static float newRuleDist = 250.0f;
                ImGui::SetNextItemWidth(110.0f);
                ImGui::InputText("##newruletag", newRuleTag, sizeof(newRuleTag));
                ImGui::SameLine();
                ImGui::SetNextItemWidth(80.0f);
                ImGui::DragFloat("##newruledist", &newRuleDist, 5.0f, 0.0f, 5000.0f, "%.0f m");
                ImGui::SameLine();
                if (ImGui::SmallButton("Add") && newRuleTag[0] != '\0')
                {
                    m.placement.minDistanceFromTags[newRuleTag] = std::max(0.0f, newRuleDist);
                    newRuleTag[0] = '\0';
                    placeChanged = true;
                }
                ImGui::TreePop();
            }

            ImGui::TextUnformatted("Biomes (none ticked = any):");
            for (const auto& biome : content->worldgen.biomes)
            {
                auto it = std::find(m.placement.biomes.begin(), m.placement.biomes.end(), biome.name);
                bool on = it != m.placement.biomes.end();
                if (ImGui::Checkbox(biome.name.c_str(), &on))
                {
                    if (on) m.placement.biomes.push_back(biome.name);
                    else m.placement.biomes.erase(it);
                    placeChanged = true;
                }
            }
            if (placeChanged) doc.setMeta(m, kKeyPlacement);
        }
        else if (m.room)
        {
            ImGui::SeparatorText("Dungeon room");
            if (ImGui::BeginCombo("Role", m.room->role.c_str()))
            {
                for (const char* r : kRoomRoles)
                    if (ImGui::Selectable(r, m.room->role == r))
                    {
                        m.room->role = r;
                        doc.setMeta(m);
                    }
                ImGui::EndCombo();
            }
            int remove = -1;
            for (size_t i = 0; i < m.room->doors.size(); ++i)
            {
                ImGui::PushID(static_cast<int>(i));
                auto& d = m.room->doors[i];
                ImGui::SetNextItemWidth(150);
                bool changed = ImGui::InputInt3("##pos", &d.pos.x);
                ImGui::SameLine();
                int dir = static_cast<int>(d.dir);
                ImGui::SetNextItemWidth(60);
                if (ImGui::Combo("##dir", &dir, "N\0E\0S\0W\0")) d.dir = static_cast<Orientation>(dir), changed = true;
                ImGui::SameLine();
                if (ImGui::SmallButton("x")) remove = static_cast<int>(i);
                char themes[128];
                std::snprintf(themes, sizeof(themes), "%s", joinTags(d.themeTags).c_str());
                ImGui::SetNextItemWidth(210);
                if (ImGui::InputText("Theme tags##themes", themes, sizeof(themes)))
                {
                    d.themeTags = splitTags(themes);
                    changed = true;
                }
                if (changed) doc.setMeta(m, kKeyRoom + i * 7);
                ImGui::PopID();
            }
            if (remove >= 0)
            {
                m.room->doors.erase(m.room->doors.begin() + remove);
                doc.setMeta(m);
            }
            if (ImGui::Button("Add doorway")) mode = StampMode::Door;
        }
        ImGui::EndDisabled();

        ImGui::Separator();
        if (ImGui::Button("Test in game")) testInGame(ctx);
        ImGui::SameLine();
        ImGui::TextDisabled(m.isDungeonRoom() ? "(walks its dungeon offline)" : m.isTownPart() ? "(an offline world of only a town that can use it)" :
                                                                                                 "(an offline world of only this stamp)");
    }
    ImGui::End();
}

void StampTool::drawMarkers(EditorContext&)
{
    if (ImGui::Begin("Markers"))
    {
        ImGui::BeginDisabled(m_previewOn);
        const auto typeName = [](int i)
        { return std::string(edit::markerTypeName(kMarkerTypes[static_cast<size_t>(i)])); };
        if (ImGui::BeginCombo("New type", typeName(markerType).c_str()))
        {
            for (int i = 0; i < static_cast<int>(kMarkerTypes.size()); ++i)
                if (ImGui::Selectable(typeName(i).c_str(), markerType == i)) markerType = i;
            ImGui::EndCombo();
        }
        ImGui::InputText("New tag", markerTag, sizeof(markerTag));
        if (ImGui::Button("Place markers (6)")) mode = StampMode::Marker;
        ImGui::Separator();
        const auto& markers = doc.state().meta.markers;
        if (selectedMarker >= static_cast<int>(markers.size())) selectedMarker = -1;
        for (size_t i = 0; i < markers.size(); ++i)
        {
            const auto& mk = markers[i];
            if (ImGui::Selectable(std::format("{}  [{}, {}, {}]  {}##{}", edit::markerTypeName(mk.type), mk.pos.x, mk.pos.y, mk.pos.z, mk.tag, i).c_str(),
                    selectedMarker == static_cast<int>(i)))
                selectedMarker = static_cast<int>(i);
        }
        if (selectedMarker >= 0)
        {
            ImGui::SeparatorText("Selected");
            StampMarker mk = markers[static_cast<size_t>(selectedMarker)];
            const u64 key = kKeyMarker + static_cast<u64>(selectedMarker);
            int type = static_cast<int>(std::find(kMarkerTypes.begin(), kMarkerTypes.end(), mk.type) - kMarkerTypes.begin());
            if (ImGui::BeginCombo("Type", typeName(type).c_str()))
            {
                for (int i = 0; i < static_cast<int>(kMarkerTypes.size()); ++i)
                    if (ImGui::Selectable(typeName(i).c_str(), type == i))
                    {
                        mk.type = kMarkerTypes[static_cast<size_t>(i)];
                        doc.setMarker(static_cast<size_t>(selectedMarker), mk);
                    }
                ImGui::EndCombo();
            }
            if (ImGui::InputInt3("Position", &mk.pos.x)) doc.setMarker(static_cast<size_t>(selectedMarker), mk, key);
            breakWhenDone(doc);
            char tag[64];
            std::snprintf(tag, sizeof(tag), "%s", mk.tag.c_str());
            if (ImGui::InputText("Tag", tag, sizeof(tag)))
            {
                mk.tag = tag;
                doc.setMarker(static_cast<size_t>(selectedMarker), mk, key + 0x1000);
            }
            breakWhenDone(doc);
            if (ImGui::Button("Delete marker"))
            {
                doc.removeMarker(static_cast<size_t>(selectedMarker));
                selectedMarker = -1;
            }
        }
        ImGui::EndDisabled();
    }
    ImGui::End();
}

void StampTool::drawZones(EditorContext&)
{
    if (ImGui::Begin("Zones"))
    {
        ImGui::BeginDisabled(m_previewOn);
        const auto typeName = [](int i)
        { return std::string(stampZoneTypeName(kZoneTypes[static_cast<size_t>(i)])); };
        if (ImGui::BeginCombo("New type", typeName(zoneType).c_str()))
        {
            for (int i = 0; i < static_cast<int>(kZoneTypes.size()); ++i)
                if (ImGui::Selectable(typeName(i).c_str(), zoneType == i)) zoneType = i;
            ImGui::EndCombo();
        }
        ImGui::InputText("New tag", zoneTag, sizeof(zoneTag));
        if (kZoneTypes[static_cast<size_t>(zoneType)] == StampZoneType::DungeonEntry)
            ImGui::TextDisabled("Tag = dungeon id (e.g. crypt)");
        else if (kZoneTypes[static_cast<size_t>(zoneType)] == StampZoneType::DungeonExit)
            ImGui::TextDisabled("Tag = empty (always active) or 'cleared' (after boss dies)");
        else if (kZoneTypes[static_cast<size_t>(zoneType)] == StampZoneType::Trigger)
            ImGui::TextDisabled("Tag = script hook name (OnTriggerEnter / OnTriggerExit)");
        else if (kZoneTypes[static_cast<size_t>(zoneType)] == StampZoneType::NoAggro)
            ImGui::TextDisabled("Tag = script handle (bq.setNoAggroZone(tag, enabled[, instance]))");
        if (ImGui::Button("Draw zone (Z)")) mode = StampMode::Zone;
        if (hasSelection)
        {
            ImGui::SameLine();
            if (ImGui::Button("From selection"))
            {
                auto [lo, hi] = ordered(selA, selB);
                if (doc.addZone({kZoneTypes[static_cast<size_t>(zoneType)], lo, hi, zoneTag}))
                    selectedZone = static_cast<int>(doc.state().meta.zones.size()) - 1;
            }
        }
        ImGui::Separator();
        const auto& zones = doc.state().meta.zones;
        if (selectedZone >= static_cast<int>(zones.size())) selectedZone = -1;
        for (size_t i = 0; i < zones.size(); ++i)
        {
            const auto& zn = zones[i];
            if (ImGui::Selectable(std::format("{}  [{},{},{}]..[{},{},{}]  {}##{}", stampZoneTypeName(zn.type), zn.min.x, zn.min.y, zn.min.z,
                                      zn.max.x, zn.max.y, zn.max.z, zn.tag, i)
                                      .c_str(),
                    selectedZone == static_cast<int>(i)))
                selectedZone = static_cast<int>(i);
        }
        if (selectedZone >= 0)
        {
            ImGui::SeparatorText("Selected");
            StampZone zn = zones[static_cast<size_t>(selectedZone)];
            const u64 key = kKeyZone + static_cast<u64>(selectedZone) * 8;
            int type = static_cast<int>(std::find(kZoneTypes.begin(), kZoneTypes.end(), zn.type) - kZoneTypes.begin());
            if (ImGui::BeginCombo("Type", typeName(type).c_str()))
            {
                for (int i = 0; i < static_cast<int>(kZoneTypes.size()); ++i)
                    if (ImGui::Selectable(typeName(i).c_str(), type == i))
                    {
                        zn.type = kZoneTypes[static_cast<size_t>(i)];
                        doc.setZone(static_cast<size_t>(selectedZone), zn);
                    }
                ImGui::EndCombo();
            }
            if (ImGui::InputInt3("Min", &zn.min.x)) doc.setZone(static_cast<size_t>(selectedZone), zn, key);
            breakWhenDone(doc);
            if (ImGui::InputInt3("Max", &zn.max.x)) doc.setZone(static_cast<size_t>(selectedZone), zn, key + 1);
            breakWhenDone(doc);
            char tag[64];
            std::snprintf(tag, sizeof(tag), "%s", zn.tag.c_str());
            if (ImGui::InputText("Tag", tag, sizeof(tag)))
            {
                zn.tag = tag;
                doc.setZone(static_cast<size_t>(selectedZone), zn, key + 2);
            }
            breakWhenDone(doc);
            if (zn.type == StampZoneType::DungeonEntry)
            {
                char themes[128];
                std::snprintf(themes, sizeof(themes), "%s", joinTags(zn.themeTags).c_str());
                if (ImGui::InputText("Theme tags", themes, sizeof(themes)))
                {
                    zn.themeTags = splitTags(themes);
                    doc.setZone(static_cast<size_t>(selectedZone), zn, key + 7);
                }
                breakWhenDone(doc);
                ImGui::TextDisabled("Comma-separated themes (empty = any room)");
                if (ImGui::Checkbox("Single use on completion", &zn.singleUse))
                    doc.setZone(static_cast<size_t>(selectedZone), zn, key + 8);
            }
            if (zn.type == StampZoneType::NoAggro)
            {
                if (ImGui::Checkbox("Enabled", &zn.enabled)) doc.setZone(static_cast<size_t>(selectedZone), zn, key + 3);
                if (ImGui::Checkbox("No aggro", &zn.noAggro)) doc.setZone(static_cast<size_t>(selectedZone), zn, key + 4);
                if (ImGui::Checkbox("Non-attackable", &zn.nonAttackable)) doc.setZone(static_cast<size_t>(selectedZone), zn, key + 5);
                if (ImGui::Checkbox("Immobile", &zn.immobile)) doc.setZone(static_cast<size_t>(selectedZone), zn, key + 6);
            }
            if (hasSelection && ImGui::Button("Set bounds from selection"))
            {
                std::tie(zn.min, zn.max) = ordered(selA, selB);
                doc.setZone(static_cast<size_t>(selectedZone), zn);
            }
            if (ImGui::Button("Delete zone"))
            {
                doc.removeZone(static_cast<size_t>(selectedZone));
                selectedZone = -1;
            }
        }
        ImGui::EndDisabled();
    }
    ImGui::End();
}

void StampTool::drawDecorGizmoBar(EditorContext& ctx, float topY)
{
    if (!ctx.gizmo) return;
    const glm::vec4 r = (ctx.viewRect.z > 1.0f && ctx.viewRect.w > 1.0f) ? ctx.viewRect : glm::vec4(0.0f, 0.0f, ctx.view.size.x, ctx.view.size.y);
    ImGui::SetNextWindowPos(ImVec2(r.x + r.z * 0.5f, topY), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.86f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoDocking;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(7.0f, 4.0f));
    if (ImGui::Begin("##StampDecorGizmoBar", nullptr, flags))
    {
        Gizmo& g = *ctx.gizmo;
        if (pillButton("Select", g.mode == GizmoMode::Select, "Select (Q)")) g.mode = GizmoMode::Select;
        ImGui::SameLine();
        if (pillButton("Move", g.mode == GizmoMode::Move, "Move (W)")) g.mode = GizmoMode::Move;
        ImGui::SameLine();
        if (pillButton("Rotate", g.mode == GizmoMode::Rotate, "Rotate (E)")) g.mode = GizmoMode::Rotate;
        ImGui::SameLine();
        if (pillButton("Scale", g.mode == GizmoMode::Scale, "Scale (R)")) g.mode = GizmoMode::Scale;
        ImGui::SameLine();
        if (pillButton(g.localAxes ? "Local" : "World", g.localAxes, "Toggle Local / World gizmo axes")) g.localAxes = !g.localAxes;
        ImGui::SameLine();
        if (pillButton(g.snapEnabled ? "Snap: ON" : "Snap: OFF", g.snapEnabled, "Toggle Gizmo grid/angle snapping")) g.snapEnabled = !g.snapEnabled;
        ImGui::SameLine();
        if (pillButton(decorPlaceMode ? "Click: Place" : "Click: Select", decorPlaceMode, "Toggle left-click between Select (Shift+click places) and Place"))
            decorPlaceMode = !decorPlaceMode;
    }
    ImGui::End();
    ImGui::PopStyleVar(5);
}

int StampTool::pickDecoration(const client::Ray& ray, std::span<const glm::mat4> decMats, glm::vec3* hitPos) const
{
    const auto& decs = doc.state().meta.decorations;
    int best = -1;
    float bestT = 1e30f;
    glm::vec3 bestP(0.0f);
    for (size_t i = 0; i < decs.size(); ++i)
    {
        glm::vec3 bmin(-0.22f, 0.0f, -0.22f), bmax(0.22f, 0.45f, 0.22f);
        if (m_models)
            if (const model::Model* m = m_models->model(decs[i].model))
            {
                bmin = m->boundsMin;
                bmax = m->boundsMax;
            }
        // Pad thin boxes slightly so flat rugs/sconces are easy to click.
        bmin -= glm::vec3(0.04f);
        bmax += glm::vec3(0.04f);
        const glm::mat4 inv = glm::inverse(decMats[i]);
        const glm::vec3 lo = glm::vec3(inv * glm::vec4(ray.origin, 1.0f));
        const glm::vec3 ld = glm::vec3(inv * glm::vec4(ray.dir, 0.0f));
        float tmin = 0.0f, tmax = bestT;
        for (int a = 0; a < 3; ++a)
        {
            if (std::abs(ld[a]) < 1e-8f)
            {
                if (lo[a] < bmin[a] || lo[a] > bmax[a])
                {
                    tmax = -1.0f;
                    break;
                }
            }
            else
            {
                float ta = (bmin[a] - lo[a]) / ld[a], tb = (bmax[a] - lo[a]) / ld[a];
                if (ta > tb) std::swap(ta, tb);
                tmin = std::max(tmin, ta);
                tmax = std::min(tmax, tb);
            }
        }
        if (tmin <= tmax && tmin < bestT)
        {
            bestT = tmin;
            best = static_cast<int>(i);
            bestP = ray.origin + ray.dir * tmin;
        }
    }
    if (best >= 0 && hitPos) *hitPos = bestP;
    return best;
}

int StampTool::pickVfx(const client::Ray& ray, std::span<const glm::mat4> decMats) const
{
    const auto& vfxs = doc.state().meta.vfx;
    int best = -1;
    float bestT = 1e30f;
    constexpr float kR = 0.35f;
    for (size_t i = 0; i < vfxs.size(); ++i)
    {
        const glm::vec3 c = glm::vec3(evaluateStampVfx(vfxs[i], decMats)[3]);
        const glm::vec3 oc = ray.origin - c;
        const float b = glm::dot(oc, ray.dir);
        const float d2 = glm::dot(oc, oc) - b * b;
        if (d2 <= kR * kR)
        {
            const float t = -b - std::sqrt(std::max(0.0f, kR * kR - d2));
            if (t > 0.0f && t < bestT)
            {
                bestT = t;
                best = static_cast<int>(i);
            }
        }
    }
    return best;
}

void StampTool::drawDecorAndVfx(EditorContext& ctx)
{
    if (!m_catalogLoaded && ctx.assets)
    {
        m_catalogLoaded = true;
        m_propModels.clear();
        const auto propsDir = ctx.assets->paths.assetsRoot / "models" / "props";
        std::error_code ec;
        if (std::filesystem::exists(propsDir, ec))
        {
            for (const auto& e : std::filesystem::recursive_directory_iterator(propsDir, ec))
            {
                if (!e.is_regular_file() || e.path().extension() != ".bqmodel") continue;
                auto rel = std::filesystem::relative(e.path(), ctx.assets->paths.assetsRoot / "models", ec);
                if (!ec)
                {
                    rel.replace_extension();
                    m_propModels.push_back(rel.generic_string());
                }
            }
            std::sort(m_propModels.begin(), m_propModels.end());
        }
        if (!m_vfxAtlasLoaded) refreshVfxPreview(ctx);
    }

    auto rgbaToFloat = [](u32 c, float out[4])
    {
        out[0] = static_cast<float>((c >> 24) & 0xFFu) / 255.0f;
        out[1] = static_cast<float>((c >> 16) & 0xFFu) / 255.0f;
        out[2] = static_cast<float>((c >> 8) & 0xFFu) / 255.0f;
        out[3] = static_cast<float>(c & 0xFFu) / 255.0f;
    };
    auto floatToRgba = [](const float c[4]) -> u32
    {
        auto b = [](float v)
        { return static_cast<u32>(std::clamp(std::lround(v * 255.0f), 0l, 255l)); };
        return (b(c[0]) << 24) | (b(c[1]) << 16) | (b(c[2]) << 8) | b(c[3]);
    };

    if (ImGui::Begin("Decorations & VFX"))
    {
        ImGui::BeginDisabled(m_previewOn);
        ImGui::Checkbox("Preview VFX", &previewVfx);
        ImGui::SameLine();
        ImGui::Checkbox("Colliders", &showColliders);
        ImGui::SameLine();
        if (ImGui::SmallButton("Reload list"))
        {
            m_catalogLoaded = false;
            m_vfxAtlasLoaded = false;
            m_vfxSyncRevision = ~0ull;
        }
        ImGui::SetNextItemWidth(90);
        ImGui::DragFloat("Place snap", &decorSnap, 0.05f, 0.0f, 1.0f, "%.2f m");
        ImGui::SameLine();
        ImGui::Checkbox("Click places", &decorPlaceMode);

        // Quick-add palette
        ImGui::SeparatorText("Add");
        if (ImGui::BeginCombo("Prop model", newDecorModel))
        {
            for (const auto& pm : m_propModels)
                if (ImGui::Selectable(pm.c_str(), pm == newDecorModel))
                    std::snprintf(newDecorModel, sizeof(newDecorModel), "%s", pm.c_str());
            ImGui::EndCombo();
        }
        if (ImGui::Button("Decor mode (9)")) mode = StampMode::Decor;
        ImGui::SameLine();
        if (ImGui::Button("Add at center"))
        {
            StampDecoration d;
            d.model = newDecorModel;
            d.pos = {doc.size().x * 0.5f, static_cast<float>(doc.state().meta.anchor.y), doc.size().z * 0.5f};
            if (doc.addDecoration(d))
            {
                selectedDecor = static_cast<int>(doc.state().meta.decorations.size()) - 1;
                selectedVfx = -1;
                mode = StampMode::Decor;
            }
        }
        if (ImGui::BeginCombo("VFX effect", newVfxEffect))
        {
            for (const auto& vn : m_vfxNames)
                if (ImGui::Selectable(vn.c_str(), vn == newVfxEffect))
                    std::snprintf(newVfxEffect, sizeof(newVfxEffect), "%s", vn.c_str());
            ImGui::EndCombo();
        }
        if (ImGui::Button("VFX mode (0)")) mode = StampMode::Vfx;

        // Hierarchical Outliner with drag-and-drop parenting
        ImGui::SeparatorText("Outliner (drag onto a prop to parent)");
        const auto decs = doc.state().meta.decorations; // snapshot so reparent/delete during tree draw is safe
        const auto vfxs = doc.state().meta.vfx;
        if (selectedDecor >= static_cast<int>(decs.size())) selectedDecor = -1;
        if (selectedVfx >= static_cast<int>(vfxs.size())) selectedVfx = -1;

        int pendingReparentDec = -1, pendingReparentDecTarget = -2;
        int pendingReparentVfx = -1, pendingReparentVfxTarget = -2;

        // Root drop target (unparent)
        ImGui::Selectable("Stamp Root (drop here to unparent)", false);
        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("STAMP_DECOR"))
            {
                pendingReparentDec = *static_cast<const int*>(p->Data);
                pendingReparentDecTarget = -1;
            }
            if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("STAMP_VFX"))
            {
                pendingReparentVfx = *static_cast<const int*>(p->Data);
                pendingReparentVfxTarget = -1;
            }
            ImGui::EndDragDropTarget();
        }

        auto drawVfxRow = [&](size_t vi)
        {
            const auto& v = vfxs[vi];
            ImGui::TreeNodeEx(std::format("[VFX] {}##vfx{}", v.effect, vi).c_str(),
                ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth |
                    (selectedVfx == static_cast<int>(vi) ? ImGuiTreeNodeFlags_Selected : 0));
            if (ImGui::IsItemClicked())
            {
                selectedVfx = static_cast<int>(vi);
                selectedDecor = -1;
                mode = StampMode::Vfx;
            }
            if (ImGui::BeginDragDropSource())
            {
                int idx = static_cast<int>(vi);
                ImGui::SetDragDropPayload("STAMP_VFX", &idx, sizeof(idx));
                ImGui::Text("VFX: %s", v.effect.c_str());
                ImGui::EndDragDropSource();
            }
        };

        auto drawDecorNode = [&](auto& self, size_t di, int depth) -> void
        {
            if (depth > 16) return;
            const auto& d = decs[di];
            bool hasKids = false;
            for (size_t k = 0; k < decs.size() && !hasKids; ++k)
                if (decs[k].parent == static_cast<i32>(di)) hasKids = true;
            for (size_t k = 0; k < vfxs.size() && !hasKids; ++k)
                if (vfxs[k].parent == static_cast<i32>(di)) hasKids = true;

            ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DefaultOpen;
            if (!hasKids) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
            if (selectedDecor == static_cast<int>(di)) flags |= ImGuiTreeNodeFlags_Selected;

            std::string title = d.name.empty() ? d.model : std::format("{} ({})", d.name, d.model);
            if (!d.colliders.empty()) title += std::format(" [C:{}]", d.colliders.size());
            const bool open = ImGui::TreeNodeEx(std::format("{}##dec{}", title, di).c_str(), flags);
            if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
            {
                if (selectedDecor != static_cast<int>(di)) selectedCollider = -1;
                selectedDecor = static_cast<int>(di);
                selectedVfx = -1;
                mode = StampMode::Decor;
            }
            if (ImGui::BeginDragDropSource())
            {
                int idx = static_cast<int>(di);
                ImGui::SetDragDropPayload("STAMP_DECOR", &idx, sizeof(idx));
                ImGui::Text("Prop: %s", title.c_str());
                ImGui::EndDragDropSource();
            }
            if (ImGui::BeginDragDropTarget())
            {
                if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("STAMP_DECOR"))
                {
                    pendingReparentDec = *static_cast<const int*>(p->Data);
                    pendingReparentDecTarget = static_cast<int>(di);
                }
                if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("STAMP_VFX"))
                {
                    pendingReparentVfx = *static_cast<const int*>(p->Data);
                    pendingReparentVfxTarget = static_cast<int>(di);
                }
                ImGui::EndDragDropTarget();
            }
            if (hasKids && open)
            {
                for (size_t k = 0; k < decs.size(); ++k)
                    if (decs[k].parent == static_cast<i32>(di)) self(self, k, depth + 1);
                for (size_t k = 0; k < vfxs.size(); ++k)
                    if (vfxs[k].parent == static_cast<i32>(di)) drawVfxRow(k);
                ImGui::TreePop();
            }
        };

        ImGui::BeginChild("##DecorOutliner", ImVec2(0, 175), ImGuiChildFlags_Borders);
        for (size_t i = 0; i < decs.size(); ++i)
            if (decs[i].parent < 0 || static_cast<size_t>(decs[i].parent) >= decs.size())
                drawDecorNode(drawDecorNode, i, 0);
        for (size_t i = 0; i < vfxs.size(); ++i)
            if (vfxs[i].parent < 0 || static_cast<size_t>(vfxs[i].parent) >= decs.size())
                drawVfxRow(i);
        ImGui::EndChild();

        if (pendingReparentDec >= 0 && pendingReparentDecTarget >= -1)
            doc.reparentDecoration(static_cast<size_t>(pendingReparentDec), pendingReparentDecTarget);
        if (pendingReparentVfx >= 0 && pendingReparentVfxTarget >= -1)
            doc.reparentVfx(static_cast<size_t>(pendingReparentVfx), pendingReparentVfxTarget);

        // Inspector for selected decoration
        if (selectedDecor >= 0 && selectedDecor < static_cast<int>(doc.state().meta.decorations.size()))
        {
            ImGui::SeparatorText("Selected Decoration");
            StampDecoration d = doc.state().meta.decorations[static_cast<size_t>(selectedDecor)];
            const u64 key = kKeyDecor + static_cast<u64>(selectedDecor) * 16;
            bool changed = false;

            if (ImGui::Button("Add Child"))
            {
                StampDecoration child;
                child.model = newDecorModel;
                child.parent = selectedDecor;
                // Place cleanly on parent's "top" socket if present, otherwise on top of its bounds.
                float topY = 0.8f;
                if (m_models)
                    if (const model::Model* pm = m_models->model(d.model))
                    {
                        if (const model::Socket* ts = pm->findSocket("top")) child.pos = ts->position;
                        else
                        {
                            topY = pm->boundsMax.y;
                            child.pos = {0.0f, topY, 0.0f};
                        }
                    }
                    else child.pos = {0.0f, topY, 0.0f};
                if (doc.addDecoration(child)) selectedDecor = static_cast<int>(doc.state().meta.decorations.size()) - 1;
            }
            ImGui::SameLine();
            if (ImGui::Button("Duplicate"))
            {
                const int created = doc.duplicateDecoration(static_cast<size_t>(selectedDecor));
                if (created >= 0) selectedDecor = created;
            }
            ImGui::SameLine();
            if (d.parent >= 0)
            {
                if (ImGui::Button("Unparent")) doc.reparentDecoration(static_cast<size_t>(selectedDecor), -1);
                ImGui::SameLine();
            }
            if (ImGui::Button("Delete"))
            {
                doc.removeDecoration(static_cast<size_t>(selectedDecor));
                selectedDecor = -1;
                selectedCollider = -1;
            }
            else
            {
                char nbuf[64], mbuf[96];
                std::snprintf(nbuf, sizeof(nbuf), "%s", d.name.c_str());
                std::snprintf(mbuf, sizeof(mbuf), "%s", d.model.c_str());
                if (ImGui::InputText("Name##sel", nbuf, sizeof(nbuf)))
                {
                    d.name = nbuf;
                    changed = true;
                }
                if (ImGui::InputText("Model##sel", mbuf, sizeof(mbuf)))
                {
                    d.model = mbuf;
                    changed = true;
                }
                if (ImGui::DragFloat3(d.parent >= 0 ? "Local pos##sel" : "Pos##sel", &d.pos.x, 0.02f)) changed = true;
                float rot[3] = {d.yaw, d.pitch, d.roll};
                if (ImGui::DragFloat3("Yaw/Pitch/Roll", rot, 1.0f))
                {
                    d.yaw = rot[0];
                    d.pitch = rot[1];
                    d.roll = rot[2];
                    changed = true;
                }
                if (ImGui::DragFloat("Scale##sel", &d.scale, 0.02f, 0.05f, 10.0f, "%.2f")) changed = true;
                float col[4];
                rgbaToFloat(d.tint, col);
                if (ImGui::ColorEdit4("Tint##sel", col))
                {
                    d.tint = floatToRgba(col);
                    changed = true;
                }

                ImGui::SeparatorText("Attached VFX & Light");
                if (ImGui::BeginCombo("VFX##sel", d.vfx.empty() ? "(none)" : d.vfx.c_str()))
                {
                    if (ImGui::Selectable("(none)", d.vfx.empty()))
                    {
                        d.vfx.clear();
                        changed = true;
                    }
                    for (const auto& vn : m_vfxNames)
                        if (ImGui::Selectable(vn.c_str(), d.vfx == vn))
                        {
                            d.vfx = vn;
                            changed = true;
                        }
                    ImGui::EndCombo();
                }
                if (!d.vfx.empty())
                {
                    char sbuf[64];
                    std::snprintf(sbuf, sizeof(sbuf), "%s", d.vfxSocket.c_str());
                    if (ImGui::InputText("VFX socket", sbuf, sizeof(sbuf)))
                    {
                        d.vfxSocket = sbuf;
                        changed = true;
                    }
                    if (ImGui::DragFloat3("VFX offset", &d.vfxOffset.x, 0.02f)) changed = true;
                }
                bool hasLight = d.light.has_value();
                if (ImGui::Checkbox("Attached light", &hasLight))
                {
                    if (hasLight) d.light = StampLight{};
                    else d.light.reset();
                    changed = true;
                }
                if (d.light)
                {
                    float lc[4];
                    rgbaToFloat(d.light->color, lc);
                    if (ImGui::ColorEdit3("Light color", lc))
                    {
                        lc[3] = 1.0f;
                        d.light->color = floatToRgba(lc);
                        changed = true;
                    }
                    if (ImGui::DragFloat("Light radius", &d.light->radius, 0.1f, 0.5f, 32.0f)) changed = true;
                    if (ImGui::DragFloat("Light intensity", &d.light->intensity, 0.05f, 0.0f, 8.0f)) changed = true;
                    if (ImGui::DragFloat3("Light offset", &d.light->offset.x, 0.02f)) changed = true;
                }

                // Compound Collision Volumes
                ImGui::SeparatorText("Collision Volumes");
                if (selectedCollider >= static_cast<int>(d.colliders.size())) selectedCollider = -1;
                auto addShape = [&](CollisionShapeType st)
                {
                    DecorationCollider c;
                    c.type = st;
                    if (st == CollisionShapeType::Box) c.offset = {0.0f, 0.5f, 0.0f};
                    else if (st == CollisionShapeType::Sphere) c.offset = {0.0f, 0.5f, 0.0f};
                    else c.offset = {0.0f, 0.5f, 0.0f};
                    d.colliders.push_back(c);
                    selectedCollider = static_cast<int>(d.colliders.size()) - 1;
                    showColliders = true;
                    changed = true;
                };
                if (ImGui::SmallButton("+ Box")) addShape(CollisionShapeType::Box);
                ImGui::SameLine();
                if (ImGui::SmallButton("+ Sphere")) addShape(CollisionShapeType::Sphere);
                ImGui::SameLine();
                if (ImGui::SmallButton("+ Cylinder")) addShape(CollisionShapeType::Cylinder);
                ImGui::SameLine();
                if (ImGui::SmallButton("+ Capsule")) addShape(CollisionShapeType::Capsule);
                if (m_models)
                    if (const model::Model* pm = m_models->model(d.model))
                    {
                        if (ImGui::SmallButton("Fit Model Bounds"))
                        {
                            DecorationCollider c;
                            c.type = CollisionShapeType::Box;
                            c.offset = (pm->boundsMin + pm->boundsMax) * 0.5f;
                            c.size = glm::max(pm->boundsMax - pm->boundsMin, glm::vec3(0.05f));
                            d.colliders.push_back(c);
                            selectedCollider = static_cast<int>(d.colliders.size()) - 1;
                            showColliders = true;
                            changed = true;
                        }
                        ImGui::SetItemTooltip("Add a box collider matching this prop model's bounding box");
                    }
                if (!d.colliders.empty())
                {
                    if (m_models && m_models->model(d.model)) ImGui::SameLine();
                    if (ImGui::SmallButton("Clear All"))
                    {
                        d.colliders.clear();
                        selectedCollider = -1;
                        changed = true;
                    }
                }
                if (d.colliders.empty())
                {
                    ImGui::TextDisabled("No colliders (walk-through decoration)");
                }
                else
                {
                    if (selectedCollider >= 0)
                    {
                        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.35f, 1.0f), "Gizmo editing shape #%d", selectedCollider);
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Edit Prop")) selectedCollider = -1;
                    }
                    int removeIdx = -1, dupIdx = -1;
                    for (size_t ci = 0; ci < d.colliders.size(); ++ci)
                    {
                        const auto& c = d.colliders[ci];
                        ImGui::PushID(static_cast<int>(ci));
                        std::string desc;
                        if (c.type == CollisionShapeType::Box)
                            desc = std::format("#{} Box ({:.2f}x{:.2f}x{:.2f})", ci, c.size.x, c.size.y, c.size.z);
                        else if (c.type == CollisionShapeType::Sphere)
                            desc = std::format("#{} Sphere (r={:.2f})", ci, c.radius);
                        else
                            desc = std::format("#{} {} (r={:.2f}, h={:.2f})", ci,
                                c.type == CollisionShapeType::Cylinder ? "Cylinder" : "Capsule", c.radius, c.height);
                        const bool isSel = selectedCollider == static_cast<int>(ci);
                        if (ImGui::Selectable(desc.c_str(), isSel, ImGuiSelectableFlags_AllowOverlap, ImVec2(ImGui::GetContentRegionAvail().x - 62.0f, 0)))
                            selectedCollider = isSel ? -1 : static_cast<int>(ci);
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Dup")) dupIdx = static_cast<int>(ci);
                        ImGui::SameLine();
                        if (ImGui::SmallButton("X")) removeIdx = static_cast<int>(ci);
                        ImGui::PopID();
                    }
                    if (dupIdx >= 0)
                    {
                        DecorationCollider copy = d.colliders[static_cast<size_t>(dupIdx)];
                        copy.offset.x += 0.25f;
                        d.colliders.push_back(copy);
                        selectedCollider = static_cast<int>(d.colliders.size()) - 1;
                        changed = true;
                    }
                    else if (removeIdx >= 0)
                    {
                        d.colliders.erase(d.colliders.begin() + removeIdx);
                        if (selectedCollider == removeIdx) selectedCollider = -1;
                        else if (selectedCollider > removeIdx) --selectedCollider;
                        changed = true;
                    }

                    if (selectedCollider >= 0 && selectedCollider < static_cast<int>(d.colliders.size()))
                    {
                        auto& c = d.colliders[static_cast<size_t>(selectedCollider)];
                        static constexpr const char* kShapeLabels[] = {"Box", "Sphere", "Cylinder", "Capsule"};
                        int st = static_cast<int>(c.type);
                        if (ImGui::Combo("Shape##col", &st, kShapeLabels, 4))
                        {
                            c.type = static_cast<CollisionShapeType>(st);
                            changed = true;
                        }
                        if (ImGui::DragFloat3("Offset##col", &c.offset.x, 0.02f)) changed = true;
                        if (c.type == CollisionShapeType::Box)
                        {
                            if (ImGui::DragFloat3("Size##col", &c.size.x, 0.02f, 0.05f, 64.0f, "%.2f"))
                            {
                                c.size = glm::max(c.size, glm::vec3(0.05f));
                                changed = true;
                            }
                        }
                        else if (c.type == CollisionShapeType::Sphere)
                        {
                            if (ImGui::DragFloat("Radius##col", &c.radius, 0.02f, 0.05f, 32.0f, "%.2f"))
                            {
                                c.radius = std::max(c.radius, 0.05f);
                                changed = true;
                            }
                        }
                        else
                        {
                            if (ImGui::DragFloat("Radius##col", &c.radius, 0.02f, 0.05f, 32.0f, "%.2f"))
                            {
                                c.radius = std::max(c.radius, 0.05f);
                                changed = true;
                            }
                            if (ImGui::DragFloat("Height##col", &c.height, 0.02f, 0.05f, 64.0f, "%.2f"))
                            {
                                c.height = std::max(c.height, 0.05f);
                                changed = true;
                            }
                        }
                        if (c.type != CollisionShapeType::Sphere)
                        {
                            float crot[3] = {c.yaw, c.pitch, c.roll};
                            if (ImGui::DragFloat3("Rotation##col", crot, 1.0f))
                            {
                                c.yaw = crot[0];
                                c.pitch = crot[1];
                                c.roll = crot[2];
                                changed = true;
                            }
                        }
                    }
                }
                if (changed) doc.setDecoration(static_cast<size_t>(selectedDecor), d, key);
                breakWhenDone(doc);
            }
        }
        else if (selectedVfx >= 0 && selectedVfx < static_cast<int>(doc.state().meta.vfx.size()))
        {
            ImGui::SeparatorText("Selected VFX");
            StampVfx v = doc.state().meta.vfx[static_cast<size_t>(selectedVfx)];
            const u64 key = kKeyVfx + static_cast<u64>(selectedVfx) * 16;
            bool changed = false;
            if (v.parent >= 0)
            {
                if (ImGui::Button("Unparent VFX")) doc.reparentVfx(static_cast<size_t>(selectedVfx), -1);
                ImGui::SameLine();
            }
            if (ImGui::Button("Delete VFX"))
            {
                doc.removeVfx(static_cast<size_t>(selectedVfx));
                selectedVfx = -1;
            }
            else
            {
                if (ImGui::BeginCombo("Effect##vsel", v.effect.c_str()))
                {
                    for (const auto& vn : m_vfxNames)
                        if (ImGui::Selectable(vn.c_str(), v.effect == vn))
                        {
                            v.effect = vn;
                            changed = true;
                        }
                    ImGui::EndCombo();
                }
                if (ImGui::DragFloat3(v.parent >= 0 ? "Local pos##vsel" : "Pos##vsel", &v.pos.x, 0.02f)) changed = true;
                if (ImGui::DragFloat("Yaw##vsel", &v.yaw, 1.0f, 0.0f, 360.0f, "%.1f deg")) changed = true;
                if (ImGui::DragFloat("Radius##vsel", &v.radius, 0.05f, 0.1f, 20.0f)) changed = true;
                float col[4];
                rgbaToFloat(v.tint, col);
                if (ImGui::ColorEdit4("Tint##vsel", col))
                {
                    v.tint = floatToRgba(col);
                    changed = true;
                }
                if (changed) doc.setVfx(static_cast<size_t>(selectedVfx), v, key);
                breakWhenDone(doc);
            }
        }
        ImGui::EndDisabled();
    }
    ImGui::End();
}

void StampTool::drawProblems(EditorContext& ctx)
{
    if (doc.revision() != m_issuesRevision)
    {
        m_issues = doc.validate();
        m_issuesRevision = doc.revision();
    }
    if (ImGui::Begin(m_issues.empty() ? "Problems###StampProblems" : std::format("Problems ({})###StampProblems", m_issues.size()).c_str()))
    {
        if (m_issues.empty()) ImGui::TextDisabled("None: the game will load this stamp.");
        for (size_t i = 0; i < m_issues.size(); ++i)
        {
            const auto& is = m_issues[i];
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.55f, 0.45f, 1));
            if (ImGui::Selectable(std::format("{}##{}", is.message, i).c_str(), is.pos && highlight == is.pos) && is.pos)
            {
                highlight = is.pos;
                if (ctx.camera) ctx.camera->target = glm::vec3(*is.pos) + 0.5f;
                if (is.pos->y > cutLayer || (solo && is.pos->y != cutLayer)) cutLayer = is.pos->y;
            }
            ImGui::PopStyleColor();
        }
        if (highlight && ImGui::SmallButton("Clear highlight")) highlight.reset();
    }
    ImGui::End();
}

void StampTool::drawPreview(EditorContext& ctx)
{
    if (ImGui::Begin("Terrain preview"))
    {
        ImGui::InputScalar("Seed", ImGuiDataType_U64, &m_previewOpts.seed);
        if (ImGui::BeginCombo("Biome", m_previewOpts.biome.empty() ? "(any)" : m_previewOpts.biome.c_str()))
        {
            if (ImGui::Selectable("(any)", m_previewOpts.biome.empty())) m_previewOpts.biome.clear();
            for (const auto& b : content->worldgen.biomes)
                if (ImGui::Selectable(b.name.c_str(), m_previewOpts.biome == b.name)) m_previewOpts.biome = b.name;
            ImGui::EndCombo();
        }
        ImGui::TextUnformatted("Turned:");
        for (int r = 0; r < 4; ++r)
        {
            ImGui::SameLine();
            if (ImGui::RadioButton(std::format("{}##rot", r * 90).c_str(), m_previewOpts.rotation == r)) m_previewOpts.rotation = r;
        }
        auto build = [&]
        {
            m_previewError = m_preview.build(doc.state(), content->worldgen, content->blockRegistry, m_previewOpts);
            if (!m_previewError.empty())
            {
                m_previewOn = false;
                ctx.status("Terrain preview: " + m_previewError);
                return;
            }
            m_previewOn = true;
            m_previewRevision = doc.revision();
            ++m_previewBuild;
            if (ctx.camera) ctx.camera->frame(m_preview.boundsMin() - glm::vec3(6.0f), m_preview.boundsMax() + glm::vec3(6.0f));
        };
        if (!m_previewOn)
        {
            if (ImGui::Button("Show on terrain")) build();
        }
        else
        {
            if (ImGui::Button("Refresh")) build();
            ImGui::SameLine();
            if (ImGui::Button("Back to editing"))
            {
                m_previewOn = false;
                if (ctx.camera) ctx.camera->frame(glm::vec3(0.0f), glm::vec3(doc.size()));
            }
            if (m_preview.ready())
            {
                const auto& p = m_preview.placement();
                ImGui::Text("at %d, %d (ground %d), turned %d deg", p.minX, p.minZ, p.groundY, p.rotation * 90);
                if (doc.revision() != m_previewRevision) ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "The stamp changed: Refresh to see it.");
            }
            if (!m_preview.note().empty()) ImGui::TextWrapped("%s", m_preview.note().c_str());
            ImGui::TextDisabled("Editing is off while the preview shows.");
        }
        if (!m_previewError.empty()) ImGui::TextColored(ImVec4(1, 0.5f, 0.4f, 1), "%s", m_previewError.c_str());
        ImGui::TextDisabled("The game's own generator and blending (foundation, leveling, ramps).");
    }
    ImGui::End();
}

// ---- test in game ------------------------------------------------------------------------------

void StampTool::testInGame(EditorContext& ctx)
{
    const auto& meta = doc.state().meta;
    if (path.empty() || doc.dirty())
    {
        ctx.status("Save the stamp first (Ctrl+S): the game reads it from disk");
        return;
    }
    std::vector<std::string> args;
    const char* base = SDL_GetBasePath();
    const std::filesystem::path exe = std::filesystem::path(base ? base : "") / ".." / "Client" / "Client.exe";
    if (!std::filesystem::exists(exe))
    {
        ctx.status("Client not built for this configuration: " + exe.lexically_normal().string());
        return;
    }
    args.push_back(exe.lexically_normal().string());
    args.insert(args.end(), {"--no-connect", "--loose-assets", "--assets", ctx.assets->paths.assetsRoot.string()});
    if (meta.isDungeonRoom())
    {
        std::string dungeon;
        for (const auto& d : content->dungeons.dungeons())
            for (const auto& [role, ids] : d.pool)
                if (std::find(ids.begin(), ids.end(), meta.id) != ids.end()) dungeon = d.id;
        if (dungeon.empty())
        {
            ctx.status("'" + meta.id + "' isn't in any dungeon's room pool (assets/data/dungeons)");
            return;
        }
        args.insert(args.end(), {"--dungeon", dungeon});
    }
    else if (meta.isTownPart())
    {
        // The first town type founded in one of the part's biomes (scripts choose parts by
        // district, tag and biome, so that is the town most likely to use it).
        const auto* town = townForPart(*content, meta);
        if (!town)
        {
            ctx.status("No town type is founded in this part's biomes (assets/data/towns/types)");
            return;
        }
        args.insert(args.end(), {"--only-town", town->id});
    }
    else args.insert(args.end(), {"--only-stamp", meta.id});

    std::vector<const char*> argv;
    for (const auto& a : args) argv.push_back(a.c_str());
    argv.push_back(nullptr);
    SDL_Process* proc = SDL_CreateProcess(argv.data(), false);
    if (!proc)
    {
        ctx.status(std::string("Couldn't start the client: ") + SDL_GetError());
        return;
    }
    SDL_DestroyProcess(proc); // the client keeps running on its own
    ctx.status(meta.isDungeonRoom() ? "Started the client in the room's dungeon" : meta.isTownPart() ? "Started the client in a " + args.back() + " town" :
                                                                                                       "Started the client next to '" + meta.id + "'");
    BQ_LOG_INFO("editor", "test in game: {}", args.back());
}

bool containsCaseInsensitive(std::string_view haystack, std::string_view needle)
{
    if (needle.empty()) return true;
    auto it = std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(), [](char a, char b)
    { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); });
    return it != haystack.end();
}

} // namespace bq::editor
