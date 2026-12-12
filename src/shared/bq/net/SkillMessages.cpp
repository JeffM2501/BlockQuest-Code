#include "bq/net/SkillMessages.h"

#include "bq/core/BinaryIO.h"

#include <algorithm>

namespace bq::net
{

Packet encode(const SkillState& m)
{
    Packet p;
    BinaryWriter w(p);
    w.u8v(static_cast<u8>(MessageType::SkillState));
    w.u8v(m.full ? 1 : 0);
    const size_t n = std::min(m.skills.size(), kMaxSkills);
    w.u8v(static_cast<u8>(n));
    for (size_t i = 0; i < n; ++i)
    {
        w.str(m.skills[i].skill.substr(0, 64));
        w.u32v(m.skills[i].xp);
    }
    return p;
}

std::optional<SkillState> decodeSkillState(std::span<const u8> packet)
{
    if (peekType(packet) != MessageType::SkillState) return std::nullopt;
    BinaryReader r(packet);
    r.u8v();
    SkillState m;
    const u8 full = r.u8v();
    const u8 n = r.u8v();
    if (!r.ok() || full > 1 || n > kMaxSkills) return std::nullopt;
    m.full = full == 1;
    m.skills.resize(n);
    for (auto& s : m.skills)
    {
        s.skill = r.str();
        s.xp = r.u32v();
        if (!r.ok() || s.skill.empty() || s.skill.size() > 64) return std::nullopt;
    }
    if (!r.ok() || r.remaining() != 0) return std::nullopt;
    return m;
}

Packet encode(const RecipeState& m)
{
    Packet p;
    BinaryWriter w(p);
    w.u8v(static_cast<u8>(MessageType::RecipeState));
    w.u8v(m.full ? 1 : 0);
    const size_t n = std::min(m.recipes.size(), kMaxRecipes);
    w.u16v(static_cast<u16>(n));
    for (size_t i = 0; i < n; ++i) w.str(m.recipes[i].substr(0, 64));
    return p;
}

std::optional<RecipeState> decodeRecipeState(std::span<const u8> packet)
{
    if (peekType(packet) != MessageType::RecipeState) return std::nullopt;
    BinaryReader r(packet);
    r.u8v();
    RecipeState m;
    const u8 full = r.u8v();
    const u16 n = r.u16v();
    if (!r.ok() || full > 1 || n > kMaxRecipes) return std::nullopt;
    m.full = full == 1;
    m.recipes.resize(n);
    for (auto& s : m.recipes)
    {
        s = r.str();
        if (!r.ok() || s.empty() || s.size() > 64) return std::nullopt;
    }
    if (!r.ok() || r.remaining() != 0) return std::nullopt;
    return m;
}

} // namespace bq::net
