#include "bq/skills/Skills.h"

#include "bq/vfs/Vfs.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>

namespace bq
{

bool SkillDatabase::load(const vfs::Vfs& vfs, std::string* error)
{
    const auto text = vfs.readText("assets:/data/skills/skills.json");
    if (!text)
    {
        *this = {};
        return true;
    }
    return parse(*text, error);
}

bool SkillDatabase::parse(std::string_view json, std::string* error)
{
    auto fail = [&](std::string msg)
    {
        if (error) *error = "skills.json: " + std::move(msg);
        return false;
    };
    const auto j = nlohmann::json::parse(json, nullptr, false);
    if (!j.is_object()) return fail("not a JSON object");
    SkillDatabase db;
    try
    {
        db.m_maxLevel = j.value("max_level", 50);
        if (db.m_maxLevel < 2 || db.m_maxLevel > kMaxLevelLimit) return fail("max_level must be 2..99");
        double first = 50.0, growth = 1.1;
        if (j.contains("xp"))
        {
            first = j["xp"].value("first", first);
            growth = j["xp"].value("growth", growth);
        }
        if (!(first >= 1.0 && first <= 1e6 && growth >= 1.0 && growth <= 2.0)) return fail("xp.first must be 1..1000000 and xp.growth 1..2");
        db.m_starts.assign(static_cast<size_t>(db.m_maxLevel), 0);
        for (int l = 2; l <= db.m_maxLevel; ++l)
            db.m_starts[static_cast<size_t>(l - 1)] = db.m_starts[static_cast<size_t>(l - 2)] + static_cast<u64>(std::llround(first * std::pow(growth, l - 2)));
        for (const auto& s : j.value("skills", nlohmann::json::array()))
        {
            SkillDef d;
            d.id = s.at("id").get<std::string>();
            d.name = s.value("name", d.id);
            d.icon = s.value("icon", std::string());
            d.kind = s.value("kind", std::string("crafting"));
            d.materials = s.value("materials", std::vector<std::string>{});
            if (d.id.empty()) return fail("a skill without an id");
            if (d.kind != "gathering" && d.kind != "crafting") return fail("skill " + d.id + ": kind must be gathering or crafting");
            if (db.find(d.id)) return fail("skill " + d.id + " defined twice");
            for (const auto& m : d.materials)
                if (db.partSkill(m)) return fail("material category " + m + " trains two skills");
            db.m_skills.push_back(std::move(d));
        }
        db.m_partXpPerTier = j.value("part_xp_per_tier", db.m_partXpPerTier);
        auto award = [&](const char* key, Award& out)
        {
            if (!j.contains(key)) return true;
            out.skill = j[key].value("skill", std::string());
            out.xp = j[key].value("xp", 0u);
            return out.skill.empty() || db.find(out.skill) != nullptr;
        };
        if (!award("upgrade", db.m_upgrade)) return fail("upgrade.skill names no skill");
        if (!award("affix", db.m_affix)) return fail("affix.skill names no skill");
        auto levels = [&](const nlohmann::json& v, std::vector<int>& out, const char* what)
        {
            if (v.is_null()) return std::string();
            out = v.get<std::vector<int>>();
            if (out.empty()) return std::string(what) + " must not be empty";
            for (size_t i = 0; i < out.size(); ++i)
                if (out[i] < 1 || out[i] > db.m_maxLevel || (i > 0 && out[i] < out[i - 1])) return std::string(what) + " must rise, each 1..max_level";
            return std::string();
        };
        if (auto e = levels(j.value("tier_levels", nlohmann::json()), db.m_tierLevels, "tier_levels"); !e.empty()) return fail(e);
        if (j.contains("upgrade"))
            if (auto e = levels(j["upgrade"].value("levels", nlohmann::json()), db.m_upgradeLevels, "upgrade.levels"); !e.empty()) return fail(e);
        if (j.contains("xp_falloff"))
        {
            db.m_falloffGrace = j["xp_falloff"].value("grace", db.m_falloffGrace);
            db.m_falloffPerLevel = j["xp_falloff"].value("per_level", db.m_falloffPerLevel);
            if (db.m_falloffGrace < 0 || !(db.m_falloffPerLevel >= 0.0 && db.m_falloffPerLevel <= 1.0)) return fail("xp_falloff: grace must be >= 0 and per_level 0..1");
        }
        if (j.contains("perks"))
        {
            const auto& pk = j["perks"];
            Perks& p = db.m_perks;
            auto get = [&](const char* key, double& v)
            {
                v = pk.value(key, v);
                return v >= 0.0 && v <= 1.0;
            };
            if (!(get("speed_per_level", p.speedPerLevel) && get("max_speed", p.maxSpeed) && get("yield_per_level", p.yieldPerLevel) && get("max_yield", p.maxYield) &&
                    get("masterwork_per_level", p.masterworkPerLevel) && get("max_masterwork", p.maxMasterwork)))
                return fail("perks: every value must be 0..1");
            if (p.maxSpeed > 0.9) return fail("perks.max_speed must be at most 0.9");
        }
    }
    catch (const nlohmann::json::exception& e)
    {
        return fail(e.what());
    }
    *this = std::move(db);
    return true;
}

namespace
{
int levelAt(const std::vector<int>& v, int i)
{
    if (v.empty()) return 1;
    return v[static_cast<size_t>(std::clamp(i, 0, static_cast<int>(v.size()) - 1))];
}
double perk(int above, double per, double cap) { return above <= 0 ? 0.0 : std::min(cap, per * above); }
} // namespace

int SkillDatabase::tierLevel(int tier) const { return levelAt(m_tierLevels, tier - 1); }
int SkillDatabase::upgradeLevel(int step) const { return levelAt(m_upgradeLevels, step - 1); }

u32 SkillDatabase::scaledXp(u32 xp, int level, int minLevel) const
{
    const int over = level - std::max(1, minLevel) - m_falloffGrace;
    if (over <= 0) return xp;
    const double f = std::max(0.0, 1.0 - m_falloffPerLevel * over);
    return static_cast<u32>(std::lround(xp * f));
}

double SkillDatabase::speedBonus(int above) const { return perk(above, m_perks.speedPerLevel, m_perks.maxSpeed); }
double SkillDatabase::yieldChance(int above) const { return perk(above, m_perks.yieldPerLevel, m_perks.maxYield); }
double SkillDatabase::masterworkChance(int above) const { return perk(above, m_perks.masterworkPerLevel, m_perks.maxMasterwork); }

const SkillDef* SkillDatabase::find(std::string_view id) const
{
    for (const auto& s : m_skills)
        if (s.id == id) return &s;
    return nullptr;
}

u64 SkillDatabase::xpForLevel(int level) const
{
    if (m_starts.empty() || level <= 1) return 0;
    return m_starts[static_cast<size_t>(std::min(level, m_maxLevel) - 1)];
}

u32 SkillDatabase::xpToNext(int level) const
{
    if (level < 1 || level >= m_maxLevel) return 0;
    return static_cast<u32>(xpForLevel(level + 1) - xpForLevel(level));
}

int SkillDatabase::levelOf(u64 xp) const
{
    if (m_starts.empty()) return 1;
    // The last start at or below xp.
    const auto it = std::upper_bound(m_starts.begin(), m_starts.end(), xp);
    return static_cast<int>(it - m_starts.begin());
}

const SkillDef* SkillDatabase::partSkill(std::string_view category) const
{
    for (const auto& s : m_skills)
        if (std::find(s.materials.begin(), s.materials.end(), category) != s.materials.end()) return &s;
    return nullptr;
}

u64 SkillSet::xp(std::string_view id) const
{
    const auto it = m_xp.find(id);
    return it == m_xp.end() ? 0 : it->second;
}

int SkillSet::add(const SkillDatabase& db, const std::string& id, u32 amount)
{
    if (amount == 0 || !db.find(id)) return 0;
    u64& x = m_xp[id];
    const int before = db.levelOf(x);
    x = std::min(db.xpCap(), x + amount);
    const int after = db.levelOf(x);
    return after > before ? after : 0;
}

void SkillSet::set(const std::string& id, u64 xp)
{
    if (xp == 0) m_xp.erase(id);
    else m_xp[id] = xp;
}

} // namespace bq
