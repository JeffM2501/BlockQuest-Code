#pragma once
// Achievements (Stage 15 milestone 11; docs/ACHIEVEMENTS.md). assets:/data/achievements/*.json:
// categories and achievements. Each achievement is one counter:
// - a count kind (kill, dungeon, world_boss, quest, fish, gather, craft) adds up what the server
//   reports (`script`: only bq.achievement.add counts it), when it matches every entry of `of` (a creature, dungeon, quest or item id, or a
//   tag such as "rare", "boss" or "heroic"; empty = anything);
// - a stat kind (level, skill, towns, explore) is reached when the character's value is `n`.
// Completing one gives its points, and its title if it has one.
#include "bq/core/Types.h"

#include <string>
#include <string_view>
#include <vector>

namespace bq
{
namespace vfs
{
class Vfs;
}

inline constexpr size_t kMaxAchievements = 1000;
inline constexpr size_t kMaxTitleLength = 24;

struct AchievementCategory
{
    std::string id, name;
};

struct AchievementDef
{
    std::string id, name, text, category;
    u32 points = 10;
    std::string title; // "" = none
    std::string kind;
    std::vector<std::string> of; // every entry must match the subject or one of its tags
    u32 n = 1;                   // the count, or the value to reach
    bool stat() const;           // a stat kind: progress is the character's value, not a count
};

class AchievementDatabase
{
public:
    // Loads every assets:/data/achievements/*.json. None: an empty database (no achievements).
    bool load(const vfs::Vfs& vfs, std::string* error);
    bool parse(std::string_view json, std::string_view file, std::string* error); // adds one file

    const AchievementDef* find(std::string_view id) const;
    const std::vector<AchievementDef>& all() const { return m_defs; }
    const std::vector<AchievementCategory>& categories() const { return m_categories; }
    const AchievementCategory* category(std::string_view id) const;
    // The achievement whose title this is, or null.
    const AchievementDef* byTitle(std::string_view title) const;
    bool empty() const { return m_defs.empty(); }

    static bool countKind(std::string_view kind);
    static bool statKind(std::string_view kind);
    // Whether a counted thing (subject, with its tags) is one `def` counts.
    static bool matches(const AchievementDef& def, std::string_view subject, const std::vector<std::string>& tags);

private:
    std::vector<AchievementCategory> m_categories;
    std::vector<AchievementDef> m_defs;
};

} // namespace bq
