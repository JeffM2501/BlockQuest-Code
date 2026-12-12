#pragma once
// Skill messages (Stage 10, protocol v17; docs/SKILLS.md, docs/NETWORK_PROTOCOL.md). Both sides
// load the same skills.json (the content hash matches), so the message carries ids and total XP;
// the client works out levels itself.
#include "bq/net/Protocol.h"

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace bq::net
{

inline constexpr size_t kMaxSkills = 64;

// Server -> owner: `full` at join (every skill with XP; forget the rest), then the skills whose XP
// changed.
struct SkillState
{
    bool full = false;
    struct Entry
    {
        std::string skill; // <= 64
        u32 xp = 0;        // total
    };
    std::vector<Entry> skills;
};

Packet encode(const SkillState& m);
std::optional<SkillState> decodeSkillState(std::span<const u8> p);

inline constexpr size_t kMaxRecipes = 1024;

// Server -> owner: the recipes learned from scrolls (basic ones are known to all and never sent).
// `full` at join (forget the rest), then the newly learned ones.
struct RecipeState
{
    bool full = false;
    std::vector<std::string> recipes; // ids, each <= 64
};

Packet encode(const RecipeState& m);
std::optional<RecipeState> decodeRecipeState(std::span<const u8> p);

} // namespace bq::net
