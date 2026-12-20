// Stage 8 drift guards: the guides in code/docs (ENGINEERING_GUIDE.md, ART_GUIDE.md) against the
// shipped content and the live engine. When one of these fails, either the guide or the code
// changed without the other; fix whichever is wrong.
#include <doctest.h>

#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/model/Animation.h"
#include "bq/model/AvatarAnim.h"
#include "bq/model/Model.h"
#include "bq/schema/Stamp.h"
#include "bq/script/ScriptHost.h"
#include "bq/sim/EventBus.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <nlohmann/json.hpp>
#include <sol/sol.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace bq;
using namespace bq::model;
namespace fs = std::filesystem;

namespace
{

struct Workspace
{
    vfs::AssetSystem assets;
    fs::path docs;
    std::string engineering, art;
    bool ok = false;
    Workspace()
    {
        if (!vfs::initAssetSystem(assets, CommandLine{})) return;
        docs = assets.paths.assetsRoot.parent_path() / "code" / "docs";
        engineering = readFile(docs / "ENGINEERING_GUIDE.md");
        art = readFile(docs / "ART_GUIDE.md");
        ok = !engineering.empty() && !art.empty();
    }
    static std::string readFile(const fs::path& p)
    {
        std::ifstream f(p, std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        std::string s = ss.str();
        s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
        return s;
    }
};

const Workspace& ws()
{
    static Workspace w;
    return w;
}

std::vector<std::string> splitLines(const std::string& text)
{
    std::vector<std::string> out;
    std::stringstream ss(text);
    for (std::string line; std::getline(ss, line);) out.push_back(line);
    return out;
}

// The text under the first heading that starts with `heading` (e.g. "### 4.2"), up to the next
// heading of the same or a higher level.
std::string section(const std::string& text, const std::string& heading)
{
    const auto lines = splitLines(text);
    const size_t level = heading.find(' ');
    std::string out;
    bool in = false;
    for (const auto& l : lines)
    {
        if (!in)
        {
            in = l.starts_with(heading);
            continue;
        }
        const size_t hashes = l.find_first_not_of('#');
        if (hashes > 0 && hashes != std::string::npos && hashes <= level && l[hashes] == ' ') break;
        out += l + "\n";
    }
    return out;
}

// The rows of the first table whose header line starts with `header`.
std::vector<std::string> tableRows(const std::string& text, const std::string& header)
{
    const auto lines = splitLines(text);
    std::vector<std::string> rows;
    for (size_t i = 0; i < lines.size(); ++i)
    {
        if (!lines[i].starts_with(header)) continue;
        for (size_t j = i + 2; j < lines.size() && lines[j].starts_with("|"); ++j) rows.push_back(lines[j]);
        break;
    }
    return rows;
}

// The `code` spans of a table row's first cell (an escaped \| doesn't end the cell).
std::vector<std::string> firstCellCodes(const std::string& row)
{
    size_t end = 1;
    while (end < row.size() && !(row[end] == '|' && row[end - 1] != '\\')) ++end;
    const std::string cell = row.substr(1, end - 1);
    std::vector<std::string> out;
    for (size_t a = cell.find('`'); a != std::string::npos; a = cell.find('`', a))
    {
        const size_t b = cell.find('`', a + 1);
        if (b == std::string::npos) break;
        out.push_back(cell.substr(a + 1, b - a - 1));
        a = b + 1;
    }
    return out;
}

std::string join(const std::set<std::string>& s)
{
    std::string out;
    for (const auto& x : s) out += (out.empty() ? "" : ", ") + x;
    return out;
}

// Every marked example: `<!-- example: assets:/PATH[#ID] -->` followed by a fenced block.
struct Example
{
    std::string guide, path, id, lang, body;
    std::string problem; // set when the marker isn't followed by a fenced block
};

std::vector<Example> examples(const std::string& guide, const std::string& text)
{
    std::vector<Example> out;
    const std::string tag = "<!-- example: assets:/";
    for (size_t at = text.find(tag); at != std::string::npos; at = text.find(tag, at + 1))
    {
        if (at > 0 && text[at - 1] == '`') continue; // the syntax written as inline code, in prose
        Example e;
        e.guide = guide;
        const size_t close = text.find(" -->", at);
        if (close == std::string::npos)
        {
            e.problem = "an example marker without its closing -->";
            out.push_back(std::move(e));
            break;
        }
        const std::string target = text.substr(at + tag.size(), close - at - tag.size());
        e.path = target.substr(0, target.find('#'));
        if (target.find('#') != std::string::npos) e.id = target.substr(target.find('#') + 1);
        // The fenced block must come right after the marker (only blank space between).
        const size_t fence = text.find_first_not_of(" \n", close + 4);
        const size_t langEnd = fence == std::string::npos ? fence : text.find('\n', fence);
        const size_t endFence = langEnd == std::string::npos ? langEnd : text.find("```", langEnd);
        if (fence == std::string::npos || text.compare(fence, 3, "```") != 0 || endFence == std::string::npos)
        {
            e.problem = "the marker for " + target + " isn't followed by a fenced code block";
            out.push_back(std::move(e));
            continue;
        }
        e.lang = text.substr(fence + 3, langEnd - fence - 3);
        const size_t lineStart = text.rfind('\n', fence) + 1;
        const size_t indent = fence - lineStart; // a fence inside a list item is indented
        std::string body;
        for (const auto& l : splitLines(text.substr(langEnd + 1, endFence - langEnd - 1)))
            body += (l.size() >= indent && l.find_first_not_of(' ') >= indent ? l.substr(indent) : l) + "\n";
        e.body = body;
        out.push_back(std::move(e));
    }
    return out;
}

std::string trim(const std::string& s)
{
    const size_t a = s.find_first_not_of(" \t\n");
    const size_t b = s.find_last_not_of(" \t\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

} // namespace

TEST_CASE("Guides: every marked example matches the shipped file")
{
    const auto& w = ws();
    REQUIRE_MESSAGE(w.ok, "code/docs/ENGINEERING_GUIDE.md and ART_GUIDE.md must exist");
    auto all = examples("ENGINEERING_GUIDE.md", w.engineering);
    for (auto& e : examples("ART_GUIDE.md", w.art)) all.push_back(std::move(e));
    CHECK(all.size() >= 16); // the shipped set: slate, wolf (creature, spawn, loot), pelt, leather, ...
    for (const auto& e : all)
    {
        const std::string where = e.guide + ": assets:/" + e.path + (e.id.empty() ? "" : "#" + e.id);
        CAPTURE(where);
        if (!e.problem.empty())
        {
            FAIL_CHECK(e.guide << ": " << e.problem);
            continue;
        }
        const auto file = w.assets.vfs.readText("assets:/" + e.path);
        REQUIRE_MESSAGE(file, "the example names a file that doesn't exist: " << where);
        if (e.lang == "lua")
        {
            std::string shipped = *file;
            shipped.erase(std::remove(shipped.begin(), shipped.end(), '\r'), shipped.end());
            CHECK_MESSAGE(trim(shipped) == trim(e.body), "the Lua example differs from " << where);
            continue;
        }
        REQUIRE(e.lang == "json");
        nlohmann::json want, data;
        REQUIRE_NOTHROW(want = nlohmann::json::parse(e.body));
        REQUIRE_NOTHROW(data = nlohmann::json::parse(*file));
        const nlohmann::json* found = nullptr;
        for (const auto& [key, list] : data.items())
        {
            if (!list.is_array()) continue;
            for (const auto& o : list)
                if (o.is_object() && ((o.contains("id") && o["id"] == e.id) || (o.contains("name") && o["name"] == e.id))) found = &o;
        }
        REQUIRE_MESSAGE(found, "no entry '" << e.id << "' in " << where);
        CHECK_MESSAGE(*found == want, "the guide's example differs from the shipped entry " << where << "\nguide:   " << want.dump() << "\nshipped: " << found->dump());
    }
}

TEST_CASE("Guides: the bq.* table lists exactly the server's Lua API")
{
    const auto& w = ws();
    REQUIRE(w.ok);
    std::string err;
    auto content = loadGameContent(w.assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    JobSystem jobs;
    sim::GameServerConfig cfg;
    cfg.host.contentHash = content->contentHash;
    cfg.vfs = &w.assets.vfs;
    sim::GameServer server(*content, 1337, jobs, cfg); // binds the API; never started
    REQUIRE(server.scripts());

    std::set<std::string> live;
    sol::table bq = server.scripts()->lua()["bq"];
    for (const auto& [k, v] : bq)
    {
        const std::string key = k.as<std::string>();
        if (v.get_type() == sol::type::table)
        {
            for (const auto& [k2, v2] : v.as<sol::table>()) live.insert(key + "." + k2.as<std::string>());
        }
        else
        {
            live.insert(key);
        }
    }

    std::set<std::string> documented;
    const std::regex name(R"(bq\.([A-Za-z_][A-Za-z_0-9.]*[A-Za-z_0-9]))");
    for (const auto& row : tableRows(section(w.engineering, "### 4.2"), "| Function |"))
        for (const auto& code : firstCellCodes(row))
            for (std::sregex_iterator it(code.begin(), code.end(), name), end; it != end; ++it) documented.insert((*it)[1].str());

    std::set<std::string> missing, stale;
    std::set_difference(live.begin(), live.end(), documented.begin(), documented.end(), std::inserter(missing, missing.end()));
    std::set_difference(documented.begin(), documented.end(), live.begin(), live.end(), std::inserter(stale, stale.end()));
    CHECK_MESSAGE(missing.empty(), "bq functions the guide (4.2) doesn't list: " << join(missing));
    CHECK_MESSAGE(stale.empty(), "bq functions the guide (4.2) lists that don't exist: " << join(stale));
    CHECK(live.size() >= 30);
}

TEST_CASE("Guides: the event table lists exactly the event bus's events")
{
    const auto& w = ws();
    REQUIRE(w.ok);
    std::set<std::string> live, documented;
    for (const auto& e : sim::gameEventNames()) live.insert(e);
    for (const auto& row : tableRows(section(w.engineering, "### 4.3"), "| Event |"))
        for (const auto& code : firstCellCodes(row)) documented.insert(code);
    CHECK_MESSAGE(live == documented, "event bus: " << join(live) << "\nguide 4.3: " << join(documented));
}

TEST_CASE("Guides: stamp markers, clip names, sockets and data folders match the code")
{
    const auto& w = ws();
    REQUIRE(w.ok);

    SUBCASE("every marker type has a row in the Art Guide, and every row is a marker type")
    {
        std::set<StampMarkerType> covered;
        const auto rows = tableRows(section(w.art, "## 3."), "| Marker |");
        REQUIRE_FALSE(rows.empty());
        for (const auto& row : rows)
        {
            const auto codes = firstCellCodes(row);
            REQUIRE(codes.size() == 1);
            const auto t = stampMarkerTypeFromString(codes[0]);
            CHECK_MESSAGE(t, "the marker table lists '" << codes[0] << "', which isn't a marker type");
            if (t) covered.insert(*t);
        }
        CHECK(covered.size() == 6); // MobSpawn .. Interactive
    }

    SUBCASE("every zone type has a row in the Art Guide, and every row is a zone type")
    {
        std::set<StampZoneType> covered;
        const auto rows = tableRows(section(w.art, "## 3."), "| Zone |");
        REQUIRE_FALSE(rows.empty());
        for (const auto& row : rows)
        {
            const auto codes = firstCellCodes(row);
            REQUIRE(codes.size() == 1);
            const auto t = stampZoneTypeFromString(codes[0]);
            CHECK_MESSAGE(t, "the zone table lists '" << codes[0] << "', which isn't a zone type");
            if (t) covered.insert(*t);
        }
        CHECK(covered.size() == 4); // DungeonEntry, DungeonExit, Trigger, Custom
    }

    SUBCASE("the clip table lists exactly the clip roles the game plays")
    {
        std::set<std::string> live, documented;
        for (size_t i = 0; i < kClipRoleCount; ++i) live.insert(std::string(clipRoleName(static_cast<ClipRole>(i))));
        for (const auto& row : tableRows(section(w.art, "## 5."), "| Clip | Plays when |"))
            for (const auto& code : firstCellCodes(row)) documented.insert(code);
        CHECK_MESSAGE(live == documented, "clip roles: " << join(live) << "\nguide: " << join(documented));
    }

    SUBCASE("the socket list is the humanoid model's sockets")
    {
        const std::string lead = "**Sockets** are where gear goes:";
        const size_t at = w.art.find(lead);
        REQUIRE(at != std::string::npos);
        const std::string sentence = w.art.substr(at, w.art.find(". ", at) - at);
        std::set<std::string> documented;
        for (size_t a = sentence.find('`'); a != std::string::npos; a = sentence.find('`', a))
        {
            const size_t b = sentence.find('`', a + 1);
            documented.insert(sentence.substr(a + 1, b - a - 1));
            a = b + 1;
        }
        const auto bytes = w.assets.vfs.read("assets:/models/humanoid.bqmodel");
        REQUIRE(bytes);
        const auto res = readModel(*bytes);
        REQUIRE_MESSAGE(res.model, res.error);
        std::set<std::string> live;
        for (const auto& s : res.model->sockets) live.insert(s.name);
        CHECK_MESSAGE(live == documented, "humanoid sockets: " << join(live) << "\nguide: " << join(documented));
    }

    SUBCASE("every folder under assets/data is in the Engineering Guide")
    {
        const fs::path data = w.assets.paths.assetsRoot / "data";
        for (const auto& entry : fs::directory_iterator(data))
        {
            if (!entry.is_directory()) continue;
            const std::string dir = "data/" + entry.path().filename().string();
            CHECK_MESSAGE(w.engineering.find(dir) != std::string::npos, "the guide never mentions assets/" << dir);
        }
    }
}

TEST_CASE("Guides: the worked example (the wolf den) loads and fits together")
{
    const auto& w = ws();
    REQUIRE(w.ok);
    std::string err;
    auto content = loadGameContent(w.assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);

    // The slate block and both of its textures.
    const auto slate = std::find_if(content->blocks.begin(), content->blocks.end(), [](const BlockDef& b)
    { return b.name == "slate"; });
    REQUIRE(slate != content->blocks.end());
    for (const auto& t : slate->faceTextures)
        CHECK_MESSAGE(w.assets.vfs.read("assets:/textures/blocks/" + t + ".png"), "missing texture " << t);

    // The wolf: model, its own clips (every track binds), loot and spawn table.
    const CreatureDef* wolf = content->combat.creature("wolf");
    REQUIRE(wolf);
    CHECK(wolf->model == "wolf");
    CHECK(wolf->clips == std::vector<std::string>{"wolf"});
    CHECK(wolf->loot == "wolf_drops");
    const auto modelBytes = w.assets.vfs.read("assets:/models/wolf.bqmodel");
    REQUIRE(modelBytes);
    const auto model = readModel(*modelBytes);
    REQUIRE_MESSAGE(model.model, model.error);
    CHECK(model.model->findSet("upper_body"));
    CHECK(model.model->findSet("lower_body"));
    for (const char* clipName : {"idle", "walk", "run", "attack", "hit", "death"})
    {
        CAPTURE(clipName);
        const auto bytes = w.assets.vfs.read(std::string("assets:/animations/wolf/") + clipName + ".bqanim");
        REQUIRE(bytes);
        const auto clip = readClip(*bytes);
        REQUIRE_MESSAGE(clip.clip, clip.error);
        CHECK(bindClip(*clip.clip, *model.model).missing.empty());
        if (std::string(clipName) == "attack")
            CHECK(std::any_of(clip.clip->events.begin(), clip.clip->events.end(), [](const auto& e)
            { return e.name == "hit"; }));
    }
    const SpawnTableDef* table = content->combat.spawnTable("wolf");
    REQUIRE(table);
    REQUIRE(table->entries.size() == 1);
    CHECK(table->entries[0].creature == "wolf");

    // Pelts → leather → a hide material → a grip part the sword takes.
    const auto& items = content->items;
    const RecipeDef* recipe = items.recipe("wolf_leather");
    REQUIRE(recipe);
    CHECK(recipe->station == "workbench");
    REQUIRE(recipe->inputs.size() == 1);
    CHECK(recipe->inputs[0].item == "wolf_pelt");
    const MaterialDef* leather = items.materialForItem("wolf_leather");
    REQUIRE(leather);
    CHECK(leather->category == MaterialCategory::Hide);
    const PartDef* wrap = items.part("hide_wrap");
    REQUIRE(wrap);
    CHECK(wrap->accepts(MaterialCategory::Hide));
    const GearDef* sword = items.gear("sword");
    REQUIRE(sword);
    const auto hilt = std::find_if(sword->parts.begin(), sword->parts.end(), [](const GearPartSlot& s)
    { return s.name == "hilt"; });
    REQUIRE(hilt != sword->parts.end());
    CHECK(std::find(hilt->accepts.begin(), hilt->accepts.end(), "hide_wrap") != hilt->accepts.end());

    // The den: in the forest, spawning wolves.
    const CookedStamp* den = content->stamps.find("wolf_den");
    REQUIRE(den);
    CHECK(den->meta.placement.biomes == std::vector<std::string>{"forest"});
    CHECK(std::any_of(den->meta.markers.begin(), den->meta.markers.end(),
        [](const StampMarker& m)
    { return m.type == StampMarkerType::MobSpawn && m.tag == "wolf"; }));
}
