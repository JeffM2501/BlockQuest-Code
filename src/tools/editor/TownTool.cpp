#include "TownTool.h"

#include "EditorDraw.h"

#include "bq/core/CommandLine.h"
#include "bq/core/Log.h"
#include "bq/worldgen/WorldPreview.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <format>

namespace bq::editor
{

namespace
{

using edit::TownJson;

constexpr std::array<const char*, 4> kTiers = {"hamlet", "village", "town", "city"};

// Merge keys for fields typed or dragged (one undo step per field edit).
constexpr u64 kKeyField = 0x54570001;

u64 fieldKey(std::string_view key)
{
    u64 h = kKeyField;
    for (char c : key) h = h * 131 + static_cast<u8>(c);
    return h;
}

void breakWhenDone(edit::TownDocument& doc)
{
    if (ImGui::IsItemDeactivatedAfterEdit()) doc.breakMerge();
}

std::string str(const TownJson* v, std::string fallback = {}) { return v && v->is_string() ? v->get<std::string>() : fallback; }
double num(const TownJson* v, double fallback) { return v && v->is_number() ? v->get<double>() : fallback; }

std::vector<std::string> strings(const TownJson* v)
{
    std::vector<std::string> out;
    if (v && v->is_array())
        for (const auto& e : *v)
            if (e.is_string()) out.push_back(e.get<std::string>());
    return out;
}

// A text field bound to a top-level string key.
void textField(edit::TownDocument& doc, const char* label, const std::string& key)
{
    char buf[128];
    std::snprintf(buf, sizeof(buf), "%s", str(doc.value(key)).c_str());
    if (ImGui::InputText(label, buf, sizeof(buf))) doc.set(key, std::string(buf), fieldKey(key));
    breakWhenDone(doc);
}

// Checkboxes for a list of names stored as a string array; an empty list is stored as absent
// when `dropEmpty` (biomes: none = any).
void nameChecks(edit::TownDocument& doc, const std::string& key, const std::vector<std::string>& names, bool dropEmpty)
{
    auto list = strings(doc.value(key));
    for (const auto& n : names)
    {
        auto it = std::find(list.begin(), list.end(), n);
        bool on = it != list.end();
        if (ImGui::Checkbox(n.c_str(), &on))
        {
            if (on) list.push_back(n);
            else list.erase(it);
            doc.set(key, list.empty() && dropEmpty ? TownJson() : TownJson(list));
            list = strings(doc.value(key));
        }
    }
}

} // namespace

TownTool::TownTool(const GameContent& c) : content(&c) { newDocument(); }

TownTool::~TownTool() { clearLayout(); }

void TownTool::newDocument()
{
    clearLayout();
    doc.newFile();
    m_problems.clear();
}

void TownTool::nameNew(const std::string& id)
{
    // "snow_village" -> "Snow Village"
    std::string title;
    bool upper = true;
    for (char ch : id)
    {
        if (ch == '_' || ch == '-')
        {
            title += ' ';
            upper = true;
            continue;
        }
        title += upper ? static_cast<char>(std::toupper(static_cast<unsigned char>(ch))) : ch;
        upper = false;
    }
    doc.set("id", id);
    doc.set("name", title);
}

std::string TownTool::openFile(const std::filesystem::path& file)
{
    std::vector<u8> bytes;
    if (!readFileBytes(file, bytes)) return "can't read " + file.string();
    std::string err;
    if (!doc.load(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), &err)) return err;
    path = file;
    clearLayout();
    m_problems.clear();
    return {};
}

std::string TownTool::saveFile(const std::filesystem::path& file)
{
    TownDef def;
    std::vector<std::string> errors;
    if (!doc.validate(content->worldgen.towns, def, errors)) return "not saved, the game would refuse it: " + errors.front();
    if (auto err = writeFileAtomic(file, doc.save()); !err.empty()) return err;
    doc.markSaved();
    path = file;
    return {};
}

void TownTool::applyOptions(const CommandLine& cli)
{
    if (cli.has("seed")) seed = static_cast<u64>(std::max(0, cli.getIntOr("seed", 1337)));
    if (cli.has("layout")) findSite();
}

void TownTool::clearLayout()
{
    // Parts point into the planner's stamp caches and the site into m_data: drop them first.
    m_plan.reset();
    m_life = {};
    m_heights.clear();
    m_gen.reset();
    m_data.reset();
}

bool TownTool::rebuild()
{
    clearLayout();
    m_problems.clear();
    TownDef def;
    if (!doc.validate(content->worldgen.towns, def, m_problems)) return false;
    m_data = std::make_unique<WorldGenData>(content->worldgen);
    std::string err;
    if (!m_data->towns.upsert(def, &err))
    {
        m_problems.push_back(err);
        return false;
    }
    m_data->towns.keepOnly(def.id, anyBiome);
    // Every region gets a town where the type's rules allow one (as --only-town does).
    m_data->params.towns.enabled = true;
    m_data->params.towns.density = 1.0f;
    for (auto& b : m_data->biomes) b.townDensity = 1.0f;
    m_gen = std::make_unique<WorldGenerator>(seed, *m_data, content->blockRegistry, content->stamps);
    m_laidOutRev = doc.revision();
    return true;
}

bool TownTool::findSite()
{
    m_lastFind = true;
    if (!rebuild()) return false;
    const auto t0 = std::chrono::steady_clock::now();
    const TownPlanner& towns = m_gen->placer().towns();
    const i32 R = towns.regionSize();
    const i32 rings = std::max(1, searchRadius / R);
    const i32 crx = towns.regionOf(centerX), crz = towns.regionOf(centerZ);
    std::optional<TownSite> best;
    float bestD = 1e30f;
    for (i32 rz = crz - rings; rz <= crz + rings; ++rz)
        for (i32 rx = crx - rings; rx <= crx + rings; ++rx)
            if (auto s = towns.siteInRegion(rx, rz))
            {
                const float dx = static_cast<float>(s->centerX - centerX), dz = static_cast<float>(s->centerZ - centerZ);
                if (dx * dx + dz * dz < bestD) bestD = dx * dx + dz * dz, best = s;
            }
    if (!best)
    {
        m_problems.push_back(std::format("no site within {} m: the type's biomes and relief allow none here (try Any biome, or another seed)", searchRadius));
        return false;
    }
    m_plan = towns.planInRegion(best->regionX, best->regionZ);
    layoutMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (!m_plan || !m_plan->ok())
    {
        m_problems.push_back(m_plan ? m_plan->error : std::string("the layout failed"));
        return false;
    }
    m_viewX = static_cast<float>(m_plan->site.centerX);
    m_viewZ = static_cast<float>(m_plan->site.centerZ);
    computeTerrain();
    return true;
}

bool TownTool::layOutHere()
{
    m_lastFind = false;
    if (!rebuild()) return false;
    const auto t0 = std::chrono::steady_clock::now();
    const TownDef* def = m_data->towns.find(doc.id());
    m_plan = def ? m_gen->placer().towns().planAt(*def, centerX, centerZ, seed) : nullptr;
    layoutMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (!m_plan || !m_plan->ok())
    {
        m_problems.push_back(m_plan ? m_plan->error : std::string("the layout failed"));
        return false;
    }
    m_viewX = static_cast<float>(centerX);
    m_viewZ = static_cast<float>(centerZ);
    computeTerrain();
    return true;
}

std::vector<std::string> TownTool::missingDistricts() const
{
    std::vector<std::string> out;
    if (!m_plan) return out;
    for (const auto& d : strings(doc.value("districts")))
        if (m_plan->count(d) == 0) out.push_back(d);
    return out;
}

void TownTool::computeTerrain()
{
    m_heights.clear();
    if (!m_plan || !m_gen) return;
    const auto& s = m_plan->site;
    const i32 side = 2 * s.radius + 1 + 32;
    m_cell = std::max(2, side / 160);
    m_gridX = s.minX() - 16;
    m_gridZ = s.minZ() - 16;
    m_gridW = m_gridH = (side + m_cell - 1) / m_cell;
    m_heights.resize(static_cast<size_t>(m_gridW) * static_cast<size_t>(m_gridH));
    m_lo = 1e30f;
    m_hi = -1e30f;
    for (i32 gz = 0; gz < m_gridH; ++gz)
        for (i32 gx = 0; gx < m_gridW; ++gx)
        {
            const float h = m_gen->surfaceHeight(m_gridX + gx * m_cell + m_cell / 2, m_gridZ + gz * m_cell + m_cell / 2);
            m_heights[static_cast<size_t>(gz * m_gridW + gx)] = h;
            m_lo = std::min(m_lo, h);
            m_hi = std::max(m_hi, h);
        }
    if (m_hi <= m_lo) m_hi = m_lo + 1.0f;
    m_life = buildTownLife(*m_plan, [this](i32 x, i32 z)
    { return m_gen->surfaceHeight(x, z); });
}

void TownTool::drawPanels(EditorContext& ctx)
{
    drawTypePanel(ctx);
    drawLayoutPanel(ctx);
    drawMap();
    // Lay out again once an edit is finished (not on every keystroke of a text field).
    if (m_autoLayout && m_plan && doc.revision() != m_laidOutRev && !ImGui::IsAnyItemActive())
    {
        if (m_lastFind) findSite();
        else layOutHere();
    }
}

void TownTool::drawTypePanel(EditorContext&)
{
    if (ImGui::Begin("Town type"))
    {
        textField(doc, "Id", "id");
        textField(doc, "Name", "name");
        const std::string tier = str(doc.value("tier"), "town");
        if (ImGui::BeginCombo("Tier", tier.c_str()))
        {
            for (const char* t : kTiers)
                if (ImGui::Selectable(t, tier == t)) doc.set("tier", t);
            ImGui::EndCombo();
        }
        const std::string script = str(doc.value("script"));
        if (ImGui::BeginCombo("Layout script", script.c_str()))
        {
            for (const auto& s : content->worldgen.towns.scriptNames())
                if (ImGui::Selectable(s.c_str(), script == s)) doc.set("script", s);
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("assets/data/towns/scripts/<name>.lua");

        // Names: a style from names.json, with a few it would give.
        const std::string names = str(doc.value("names"));
        if (ImGui::BeginCombo("Name style", names.empty() ? "(none: every town is called Name)" : names.c_str()))
        {
            if (ImGui::Selectable("(none)", names.empty())) doc.set("names", nullptr);
            for (const auto& id : content->worldgen.towns.nameStyleIds())
                if (ImGui::Selectable(id.c_str(), names == id)) doc.set("names", id);
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("assets/data/towns/names.json: each town gets a name from its site's seed");
        if (m_sampleRev != doc.revision())
        {
            m_sampleRev = doc.revision();
            m_sampleNames.clear();
            TownDef d;
            d.name = str(doc.value("name"), "?");
            d.names = names;
            for (u64 s = 1; s <= 6; ++s) m_sampleNames.push_back(content->worldgen.towns.townName(d, s * 0x9E3779B97F4A7C15ull));
        }
        if (!names.empty())
        {
            std::string list;
            for (const auto& n : m_sampleNames) list += (list.empty() ? "" : ", ") + n;
            ImGui::TextDisabled("e.g. %s", list.c_str());
        }

        ImGui::SeparatorText("Founding");
        float weight = static_cast<float>(num(doc.value("weight"), 1.0));
        if (ImGui::DragFloat("Weight", &weight, 0.05f, 0.0f, 100.0f, "%.2f")) doc.set("weight", std::round(weight * 100.0f) / 100.0f, fieldKey("weight"));
        breakWhenDone(doc);
        int radius = static_cast<int>(num(doc.value("radius"), 64));
        if (ImGui::SliderInt("Radius (m)", &radius, 16, 400)) doc.set("radius", radius, fieldKey("radius"));
        breakWhenDone(doc);
        ImGui::SetItemTooltip("Half the side of the square the layout must stay inside");
        int relief[2] = {0, 12};
        if (const auto* r = doc.value("relief"); r && r->is_array() && r->size() == 2) relief[0] = (*r)[0].get<int>(), relief[1] = (*r)[1].get<int>();
        if (ImGui::DragInt2("Relief (m)", relief, 0.2f, 0, 200)) doc.set("relief", TownJson::array({relief[0], std::max(relief[0], relief[1])}), fieldKey("relief"));
        breakWhenDone(doc);
        ImGui::SetItemTooltip("Natural height range allowed over the square: [min, max]");
        int minParts = static_cast<int>(num(doc.value("min_parts"), 4));
        if (ImGui::DragInt("Min parts", &minParts, 0.2f, 1, 2000)) doc.set("min_parts", minParts, fieldKey("min_parts"));
        breakWhenDone(doc);
        ImGui::TextUnformatted("Biomes (none ticked = any):");
        std::vector<std::string> biomeNames;
        for (const auto& b : content->worldgen.biomes) biomeNames.push_back(b.name);
        ImGui::PushID("biomes");
        nameChecks(doc, "biomes", biomeNames, true);
        ImGui::PopID();

        ImGui::SeparatorText("Required districts");
        std::vector<std::string> districts(kTownDistricts.begin(), kTownDistricts.end());
        ImGui::PushID("districts");
        nameChecks(doc, "districts", districts, false);
        ImGui::PopID();

        ImGui::SeparatorText("Themes (block swaps per biome)");
        auto themes = doc.value("themes") && doc.value("themes")->is_object() ? *doc.value("themes") : TownJson::object();
        const auto themeIds = content->worldgen.towns.themeIds();
        auto themeCombo = [&](const std::string& biome, const char* label)
        {
            const std::string cur = themes.contains(biome) ? themes[biome].get<std::string>() : std::string();
            if (ImGui::BeginCombo(label, cur.empty() ? "(none)" : cur.c_str()))
            {
                if (ImGui::Selectable("(none)", cur.empty())) themes.erase(biome), doc.set("themes", themes);
                for (const auto& id : themeIds)
                    if (ImGui::Selectable(id.c_str(), cur == id)) themes[biome] = id, doc.set("themes", themes);
                ImGui::EndCombo();
            }
        };
        themeCombo("*", "Any biome");
        for (const auto& b : biomeNames) themeCombo(b, b.c_str());

        ImGui::SeparatorText("Townsfolk");
        {
            TownJson folk = doc.value("folk") && doc.value("folk")->is_object() ? *doc.value("folk") : TownJson::object();
            const TownJson before = folk;
            std::vector<std::string> npcs;
            for (const auto& c : content->combat.creatures())
                if (c.npc) npcs.push_back(c.id);
            auto creatureChecks = [&](const char* key)
            {
                auto list = strings(folk.contains(key) ? &folk[key] : nullptr);
                ImGui::PushID(key);
                int col = 0;
                for (const auto& id : npcs)
                {
                    bool on = std::find(list.begin(), list.end(), id) != list.end();
                    if (col++ % 3) ImGui::SameLine();
                    if (ImGui::Checkbox(id.c_str(), &on))
                    {
                        if (on) list.push_back(id);
                        else std::erase(list, id);
                        folk[key] = list;
                    }
                }
                ImGui::PopID();
            };
            int peds = folk.value("pedestrians", 0);
            if (ImGui::SliderInt("Pedestrians", &peds, 0, 64)) folk["pedestrians"] = peds;
            ImGui::SetItemTooltip("Walk the roads and squares, day and night");
            if (peds > 0) creatureChecks("pedestrian_creatures");
            int workers = folk.value("farm_workers", 0);
            if (ImGui::SliderInt("Farm workers per farm", &workers, 0, 4)) folk["farm_workers"] = workers;
            ImGui::SetItemTooltip("Per farm-district part: in the fields during work hours, by the inn at night");
            if (workers > 0)
            {
                creatureChecks("farm_worker_creatures");
                float hours[2] = {7.0f, 19.0f};
                if (folk.contains("work_hours") && folk["work_hours"].is_array() && folk["work_hours"].size() == 2)
                    hours[0] = folk["work_hours"][0].get<float>(), hours[1] = folk["work_hours"][1].get<float>();
                if (ImGui::DragFloat2("Work hours", hours, 0.05f, 0.0f, 24.0f, "%.1f"))
                    folk["work_hours"] = TownJson::array({std::round(hours[0] * 10.0f) / 10.0f, std::round(std::max(hours[0] + 0.5f, hours[1]) * 10.0f) / 10.0f});
            }
            if (folk != before) doc.set("folk", folk.empty() ? TownJson() : folk, fieldKey("folk"));
            breakWhenDone(doc);
        }

        ImGui::SeparatorText("Script parameters (ctx.params)");
        if (doc.revision() != m_paramsRev && !ImGui::IsAnyItemActive())
        {
            const auto* p = doc.value("params");
            std::snprintf(m_params, sizeof(m_params), "%s", (p ? p->dump(2) : std::string("{}")).c_str());
            m_paramsRev = doc.revision();
            m_paramsError.clear();
        }
        ImGui::InputTextMultiline("##params", m_params, sizeof(m_params), ImVec2(-1, ImGui::GetTextLineHeight() * 16));
        if (ImGui::IsItemDeactivatedAfterEdit())
        {
            auto j = TownJson::parse(m_params, nullptr, false);
            if (j.is_discarded() || !j.is_object()) m_paramsError = "not a JSON object: not applied";
            else
            {
                m_paramsError.clear();
                doc.set("params", j);
            }
        }
        if (!m_paramsError.empty()) ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "%s", m_paramsError.c_str());
        else ImGui::TextDisabled("Applied when you leave the box; the script documents its keys");
    }
    ImGui::End();
}

void TownTool::drawLayoutPanel(EditorContext& ctx)
{
    if (ImGui::Begin("Town layout"))
    {
        int s = static_cast<int>(seed & 0x7FFFFFFF);
        if (ImGui::InputInt("World seed", &s)) seed = static_cast<u64>(std::max(0, s));
        int centre[2] = {centerX, centerZ};
        if (ImGui::InputInt2("Centre (x, z)", centre)) centerX = centre[0], centerZ = centre[1];
        ImGui::Checkbox("Any biome", &anyBiome);
        ImGui::SameLine();
        ImGui::Checkbox("Re-layout after edits", &m_autoLayout);
        if (ImGui::Button("Find a site")) findSite();
        ImGui::SetItemTooltip("The nearest place the game itself would found this town (its biomes and relief)");
        ImGui::SameLine();
        if (ImGui::Button("Lay out at centre")) layOutHere();
        ImGui::SetItemTooltip("Run the script centred on the point above, whatever the terrain");
        ImGui::SameLine();
        if (ImGui::Button("Test in game")) testInGame(ctx);

        for (const auto& p : m_problems) ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "%s", p.c_str());
        if (m_plan)
        {
            const auto& site = m_plan->site;
            ImGui::Text("%s", site.name.c_str());
            ImGui::Text("%s at %d, %d (%s): %zu parts, %zu roads, %.0f ms, %llu Lua instructions", site.def ? site.def->id.c_str() : "?",
                site.centerX, site.centerZ, m_data ? m_data->biomes[static_cast<size_t>(site.biome)].name.c_str() : "?", m_plan->parts.size(),
                m_plan->roads.size(), layoutMs, static_cast<unsigned long long>(m_plan->instructions));
            const auto missing = missingDistricts();
            if (!missing.empty())
            {
                std::string list;
                for (const auto& d : missing) list += (list.empty() ? "" : ", ") + d;
                ImGui::TextColored(ImVec4(1, 0.6f, 0.2f, 1), "Missing required districts: %s", list.c_str());
            }
            if (ImGui::BeginTable("districts", 2, ImGuiTableFlags_SizingFixedFit))
            {
                for (const char* d : kTownDistricts)
                    if (const int n = m_plan->count(d); n > 0)
                    {
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ImGui::ColorButton(d, ImGui::ColorConvertU32ToFloat4(rgbaToImGui(townDistrictColor(d))), ImGuiColorEditFlags_NoTooltip,
                            ImVec2(10, 10));
                        ImGui::SameLine();
                        ImGui::TextUnformatted(d);
                        ImGui::TableNextColumn();
                        ImGui::Text("%d", n);
                    }
                ImGui::EndTable();
            }
            ImGui::SeparatorText("Script log");
            for (const auto& line : m_plan->log) ImGui::TextWrapped("%s", line.c_str());
        }
    }
    ImGui::End();
}

void TownTool::drawMap()
{
    if (ImGui::Begin("Town map"))
    {
        if (!m_plan)
        {
            ImGui::TextDisabled("Find a site or lay out at a centre to see the town here.");
            ImGui::End();
            return;
        }
        ImGui::Checkbox("Terrain", &m_showTerrain);
        ImGui::SameLine();
        ImGui::Checkbox("Townsfolk paths", &m_showFolk);
        ImGui::SetItemTooltip("Where pedestrians walk, the farms (green) and where farm workers spend the night (star)");
        ImGui::SameLine();
        ImGui::TextDisabled("(wheel zooms, drag pans; hover a part for details)");
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        ImVec2 size = ImGui::GetContentRegionAvail();
        size.x = std::max(size.x, 64.0f);
        size.y = std::max(size.y, 64.0f);
        ImGui::InvisibleButton("map", size);
        const bool hovered = ImGui::IsItemHovered();
        if (hovered && ImGui::GetIO().MouseWheel != 0.0f) m_zoom = std::clamp(m_zoom * std::pow(1.2f, ImGui::GetIO().MouseWheel), 0.25f, 24.0f);
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
        {
            m_viewX -= ImGui::GetIO().MouseDelta.x / m_zoom;
            m_viewZ -= ImGui::GetIO().MouseDelta.y / m_zoom;
        }
        const ImVec2 mid(origin.x + size.x * 0.5f, origin.y + size.y * 0.5f);
        auto toScreen = [&](float x, float z)
        { return ImVec2(mid.x + (x - m_viewX) * m_zoom, mid.y + (z - m_viewZ) * m_zoom); };
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->PushClipRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), true);
        dl->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), IM_COL32(40, 48, 40, 255));
        if (m_showTerrain)
            for (i32 gz = 0; gz < m_gridH; ++gz)
                for (i32 gx = 0; gx < m_gridW; ++gx)
                {
                    const float t = (m_heights[static_cast<size_t>(gz * m_gridW + gx)] - m_lo) / (m_hi - m_lo);
                    const auto v = static_cast<int>(60.0f + 120.0f * t);
                    const float x = static_cast<float>(m_gridX + gx * m_cell), z = static_cast<float>(m_gridZ + gz * m_cell);
                    dl->AddRectFilled(toScreen(x, z), toScreen(x + static_cast<float>(m_cell), z + static_cast<float>(m_cell)), IM_COL32(v / 2, v, v / 2, 255));
                }
        const auto& site = m_plan->site;
        for (const auto& r : m_plan->roads)
        {
            const u32 col = IM_COL32(150, 140, 120, 255);
            if (r.rect)
                dl->AddRectFilled(toScreen(static_cast<float>(std::min(r.x1, r.x2)), static_cast<float>(std::min(r.z1, r.z2))),
                    toScreen(static_cast<float>(std::max(r.x1, r.x2) + 1), static_cast<float>(std::max(r.z1, r.z2) + 1)), col);
            else
                dl->AddLine(toScreen(static_cast<float>(r.x1) + 0.5f, static_cast<float>(r.z1) + 0.5f),
                    toScreen(static_cast<float>(r.x2) + 0.5f, static_cast<float>(r.z2) + 0.5f), col, std::max(1.0f, 2.0f * r.halfWidth * m_zoom));
        }
        const PlacedStamp* hover = nullptr;
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        for (const auto& p : m_plan->parts)
        {
            if (!p.stamp->meta.town || p.stamp->meta.town->district == "plaza") continue; // paving is drawn with the roads
            u32 c = townDistrictColor(p.stamp->meta.town->district);
            if (!p.level) c = (((c >> 24) & 0xFF) / 2 << 24) | (((c >> 16) & 0xFF) / 2 << 16) | (((c >> 8) & 0xFF) / 2 << 8) | 0xFF;
            const ImVec2 a = toScreen(static_cast<float>(p.minX), static_cast<float>(p.minZ));
            const ImVec2 b = toScreen(static_cast<float>(p.minX + p.sizeX), static_cast<float>(p.minZ + p.sizeZ));
            dl->AddRectFilled(a, b, rgbaToImGui(c));
            dl->AddRect(a, b, IM_COL32(0, 0, 0, 160));
            if (hovered && mouse.x >= a.x && mouse.x < b.x && mouse.y >= a.y && mouse.y < b.y) hover = &p;
        }
        if (m_showFolk && !m_life.empty())
        {
            for (u32 i = 0; i < m_life.nodes.size(); ++i)
                for (u32 j : m_life.nodes[i].links)
                    if (j > i)
                        dl->AddLine(toScreen(m_life.nodes[i].pos.x, m_life.nodes[i].pos.z), toScreen(m_life.nodes[j].pos.x, m_life.nodes[j].pos.z),
                            IM_COL32(255, 230, 120, 140));
            for (const auto& n : m_life.nodes) dl->AddCircleFilled(toScreen(n.pos.x, n.pos.z), 2.0f, n.underground ? IM_COL32(200, 160, 255, 220) : IM_COL32(255, 230, 120, 220));
            for (const auto& f : m_life.farms)
                dl->AddRect(toScreen(static_cast<float>(f.minX), static_cast<float>(f.minZ)), toScreen(static_cast<float>(f.maxX + 1), static_cast<float>(f.maxZ + 1)),
                    IM_COL32(120, 255, 120, 255), 0.0f, 0, 2.0f);
            const auto& ns = m_life.nodes[m_life.nightSpot].pos;
            const ImVec2 c = toScreen(ns.x, ns.z);
            for (int k = 0; k < 5; ++k)
            { // a small star
                const float a0 = static_cast<float>(k) * 1.2566371f - 1.5707963f, a1 = a0 + 2.5132741f;
                dl->AddLine(ImVec2(c.x + std::cos(a0) * 8.0f, c.y + std::sin(a0) * 8.0f), ImVec2(c.x + std::cos(a1) * 8.0f, c.y + std::sin(a1) * 8.0f),
                    IM_COL32(255, 255, 255, 255), 2.0f);
            }
        }
        dl->AddRect(toScreen(static_cast<float>(site.minX()), static_cast<float>(site.minZ())),
            toScreen(static_cast<float>(site.maxX() + 1), static_cast<float>(site.maxZ() + 1)), IM_COL32(255, 255, 255, 120), 0.0f, 0, 1.5f);
        const ImVec2 sp = toScreen(static_cast<float>(m_plan->spawnX) + 0.5f, static_cast<float>(m_plan->spawnZ) + 0.5f);
        dl->AddCircleFilled(sp, 4.0f, IM_COL32(80, 200, 255, 255));
        if (hover)
        {
            dl->AddRect(toScreen(static_cast<float>(hover->minX), static_cast<float>(hover->minZ)),
                toScreen(static_cast<float>(hover->minX + hover->sizeX), static_cast<float>(hover->minZ + hover->sizeZ)), IM_COL32(255, 255, 0, 255), 0.0f, 0,
                2.0f);
            ImGui::SetTooltip("%s (%s%s)\nat %d, %d, y %d, %d x %d, turned %d", hover->stamp->meta.id.c_str(), hover->stamp->meta.town->district.c_str(),
                hover->level ? "" : ", underground", hover->minX, hover->minZ, hover->groundY, hover->sizeX, hover->sizeZ, hover->rotation);
        }
        else if (hovered)
        {
            const float wx = m_viewX + (mouse.x - mid.x) / m_zoom, wz = m_viewZ + (mouse.y - mid.y) / m_zoom;
            ImGui::SetTooltip("%d, %d", static_cast<int>(std::floor(wx)), static_cast<int>(std::floor(wz)));
        }
        dl->PopClipRect();
    }
    ImGui::End();
}

void TownTool::testInGame(EditorContext& ctx)
{
    if (path.empty() || doc.dirty())
    {
        ctx.status("Save the town type first (Ctrl+S): the game reads it from disk");
        return;
    }
    const char* base = SDL_GetBasePath();
    const std::filesystem::path exe = std::filesystem::path(base ? base : "") / ".." / "Client" / "Client.exe";
    if (!std::filesystem::exists(exe))
    {
        ctx.status("Client not built for this configuration: " + exe.lexically_normal().string());
        return;
    }
    const std::vector<std::string> args = {exe.lexically_normal().string(), "--no-connect", "--loose-assets", "--assets",
        ctx.assets->paths.assetsRoot.string(), "--seed", std::to_string(seed), "--only-town", doc.id()};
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
    ctx.status("Started the client in a " + doc.id() + " town (seed " + std::to_string(seed) + ")");
    BQ_LOG_INFO("editor", "test in game: town {}", doc.id());
}

} // namespace bq::editor
