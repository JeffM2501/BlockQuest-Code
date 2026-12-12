#pragma once
// Gathering and crafting skills (Stage 10; docs/SKILLS.md). assets:/data/skills/skills.json defines
// the skills, the XP curve (levels 1 .. max_level) and which skill crafting a part, upgrading and
// applying runes train. Gather nodes and recipes name their own skill and XP. A character keeps
// total XP per skill (SkillSet); the level follows from the curve. Milestone 7: nodes, recipes, part
// tiers and upgrade steps need a level; XP falls off far above it; levels above it pay perks.
#include "bq/core/Types.h"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bq
{
namespace vfs
{
class Vfs;
}

struct SkillDef
{
    std::string id, name, icon;
    std::string kind;                    // "gathering" or "crafting"
    std::vector<std::string> materials;  // crafting: material categories whose parts train it
};

class SkillDatabase
{
public:
    static constexpr int kMaxLevelLimit = 99;

    // Loads assets:/data/skills/skills.json. A missing file leaves the database empty (no skills).
    bool load(const vfs::Vfs& vfs, std::string* error);
    // From JSON text (tests).
    bool parse(std::string_view json, std::string* error);

    const SkillDef* find(std::string_view id) const;
    const std::vector<SkillDef>& skills() const { return m_skills; }
    bool empty() const { return m_skills.empty(); }

    int maxLevel() const { return m_maxLevel; }
    // XP needed to go from `level` to the next one (0 at the max level).
    u32 xpToNext(int level) const;
    // Total XP at which `level` starts (level 1: 0).
    u64 xpForLevel(int level) const;
    // The level a total XP makes (1 .. maxLevel).
    int levelOf(u64 xp) const;
    // The most XP a skill can hold (the max level's start).
    u64 xpCap() const { return xpForLevel(m_maxLevel); }

    // Crafting a part of a material in this category: the skill (nullptr: none) and XP per tier.
    const SkillDef* partSkill(std::string_view category) const;
    u32 partXpPerTier() const { return m_partXpPerTier; }
    struct Award
    {
        std::string skill;
        u32 xp = 0;
    };
    const Award& upgradeAward() const { return m_upgrade; }
    const Award& affixAward() const { return m_affix; }

    // Requirements: the level of the part's skill a material tier needs, and the upgrade skill's
    // level for upgrading to +step (both at least 1; past the end of the list, its last value).
    int tierLevel(int tier) const;
    int upgradeLevel(int step) const;
    // XP after the falloff: in full up to `grace` levels above the requirement, then `per_level`
    // less for each level beyond (none at all from grace + 1/per_level above).
    u32 scaledXp(u32 xp, int level, int minLevel) const;
    // Perks for `above` levels over the requirement: gather time cut (0..max), the chance of a
    // bonus unit when harvesting or refining, the chance assembled gear comes out a masterwork (+1).
    struct Perks
    {
        double speedPerLevel = 0.01, maxSpeed = 0.4;
        double yieldPerLevel = 0.01, maxYield = 0.3;
        double masterworkPerLevel = 0.01, maxMasterwork = 0.2;
    };
    const Perks& perks() const { return m_perks; }
    double speedBonus(int above) const;
    double yieldChance(int above) const;
    double masterworkChance(int above) const;

private:
    std::vector<SkillDef> m_skills;
    int m_maxLevel = 50;
    std::vector<u64> m_starts; // m_starts[L-1]: total XP where level L starts
    u32 m_partXpPerTier = 6;
    Award m_upgrade, m_affix;
    std::vector<int> m_tierLevels{1, 1, 3, 5, 8};
    std::vector<int> m_upgradeLevels{1, 2, 4, 6, 8};
    int m_falloffGrace = 5;
    double m_falloffPerLevel = 0.1;
    Perks m_perks;
};

// One character's skills: total XP by skill id (absent = 0, level 1).
class SkillSet
{
public:
    u64 xp(std::string_view id) const;
    int level(const SkillDatabase& db, std::string_view id) const { return db.levelOf(xp(id)); }
    // Adds XP (capped at the max level). Returns the new level when it went up, else 0.
    int add(const SkillDatabase& db, const std::string& id, u32 amount);
    void set(const std::string& id, u64 xp);
    const std::map<std::string, u64, std::less<>>& all() const { return m_xp; }
    void clear() { m_xp.clear(); }
    friend bool operator==(const SkillSet&, const SkillSet&) = default;

private:
    std::map<std::string, u64, std::less<>> m_xp;
};

} // namespace bq
