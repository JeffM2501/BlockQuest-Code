#include "bq/quest/Achievements.h"

#include "bq/vfs/Vfs.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>

namespace bq
{

namespace
{
constexpr std::array<std::string_view, 8> kCountKinds{"kill", "dungeon", "world_boss", "quest", "fish", "gather", "craft", "script"};
constexpr std::array<std::string_view, 4> kStatKinds{"level", "skill", "towns", "explore"};

bool printable(std::string_view s)
{
    return std::all_of(s.begin(), s.end(), [](char c)
    { return static_cast<unsigned char>(c) >= 0x20 && c != 0x7F; });
}
} // namespace

bool AchievementDef::stat() const { return AchievementDatabase::statKind(kind); }

bool AchievementDatabase::countKind(std::string_view kind) { return std::find(kCountKinds.begin(), kCountKinds.end(), kind) != kCountKinds.end(); }
bool AchievementDatabase::statKind(std::string_view kind) { return std::find(kStatKinds.begin(), kStatKinds.end(), kind) != kStatKinds.end(); }

bool AchievementDatabase::matches(const AchievementDef& def, std::string_view subject, const std::vector<std::string>& tags)
{
    for (const auto& o : def.of)
        if (o != subject && std::find(tags.begin(), tags.end(), o) == tags.end()) return false;
    return true;
}

bool AchievementDatabase::load(const vfs::Vfs& vfs, std::string* error)
{
    *this = {};
    for (const auto& path : vfs.list("assets:/data/achievements"))
    {
        if (!path.ends_with(".json")) continue;
        const auto text = vfs.readText(path);
        if (!text || !parse(*text, path, error)) return false;
    }
    return true;
}

bool AchievementDatabase::parse(std::string_view json, std::string_view file, std::string* error)
{
    auto fail = [&](std::string msg)
    {
        if (error) *error = std::string(file) + ": " + std::move(msg);
        return false;
    };
    const auto j = nlohmann::json::parse(json, nullptr, false);
    if (!j.is_object()) return fail("not a JSON object");
    try
    {
        for (const auto& c : j.value("categories", nlohmann::json::array()))
        {
            AchievementCategory cat{c.value("id", std::string()), c.value("name", std::string())};
            if (cat.id.empty() || cat.name.empty()) return fail("a category needs an id and a name");
            if (category(cat.id)) return fail("category '" + cat.id + "' defined twice");
            m_categories.push_back(std::move(cat));
        }
        for (const auto& a : j.value("achievements", nlohmann::json::array()))
        {
            AchievementDef d;
            d.id = a.value("id", std::string());
            d.name = a.value("name", std::string());
            d.text = a.value("text", std::string());
            d.category = a.value("category", std::string());
            d.points = a.value("points", d.points);
            d.title = a.value("title", std::string());
            d.kind = a.value("kind", std::string());
            if (auto o = a.find("of"); o != a.end())
            {
                if (o->is_string()) d.of.push_back(o->get<std::string>());
                else
                    for (const auto& e : *o) d.of.push_back(e.get<std::string>());
            }
            d.n = a.value("n", d.n);
            const std::string what = "achievement '" + d.id + "': ";
            if (d.id.empty() || d.name.empty() || d.text.empty() || d.name.size() > 48 || d.text.size() > 200)
                return fail(what + "needs an id, a name (<= 48) and a text (<= 200)");
            if (find(d.id)) return fail(what + "defined twice");
            if (!category(d.category)) return fail(what + "category '" + d.category + "' is not a category (define categories first)");
            if (d.points > 100) return fail(what + "points 0..100");
            if (!countKind(d.kind) && !statKind(d.kind))
                return fail(what + "kind must be kill, dungeon, world_boss, quest, fish, gather, craft, script, level, skill, towns or explore");
            if (d.n < 1 || d.n > 1000000) return fail(what + "n 1..1000000");
            if (std::any_of(d.of.begin(), d.of.end(), [](const std::string& s)
            { return s.empty(); }))
                return fail(what + "an empty 'of'");
            if (d.kind == "skill" && d.of.size() != 1) return fail(what + "a skill achievement names one skill in 'of'");
            if ((d.kind == "level" || d.kind == "towns" || d.kind == "explore" || d.kind == "script") && !d.of.empty()) return fail(what + "'" + d.kind + "' takes no 'of'");
            if (d.title.size() > kMaxTitleLength || !printable(d.title) || d.title != std::string(d.title.c_str()))
                return fail(what + "a title is at most 24 printable characters");
            if (!d.title.empty() && byTitle(d.title)) return fail(what + "title '" + d.title + "' is given by two achievements");
            if (m_defs.size() >= kMaxAchievements) return fail("more than 1000 achievements");
            m_defs.push_back(std::move(d));
        }
    }
    catch (const nlohmann::json::exception& e)
    {
        return fail(e.what());
    }
    return true;
}

const AchievementDef* AchievementDatabase::find(std::string_view id) const
{
    for (const auto& d : m_defs)
        if (d.id == id) return &d;
    return nullptr;
}

const AchievementCategory* AchievementDatabase::category(std::string_view id) const
{
    for (const auto& c : m_categories)
        if (c.id == id) return &c;
    return nullptr;
}

const AchievementDef* AchievementDatabase::byTitle(std::string_view title) const
{
    if (title.empty()) return nullptr;
    for (const auto& d : m_defs)
        if (d.title == title) return &d;
    return nullptr;
}

} // namespace bq
