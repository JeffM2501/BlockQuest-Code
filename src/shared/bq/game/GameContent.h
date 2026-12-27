#pragma once
// Loads the core content both Server and Client need at startup, through the VFS.
#include "bq/combat/CombatData.h"
#include "bq/combat/Factions.h"
#include "bq/game/Hints.h"
#include "bq/game/NameRules.h"
#include "bq/items/ItemData.h"
#include "bq/items/NpcMarket.h"
#include "bq/model/AppearanceCatalog.h"
#include "bq/quest/Achievements.h"
#include "bq/quest/Dialogue.h"
#include "bq/quest/Quests.h"
#include "bq/schema/Definitions.h"
#include "bq/skills/Fishing.h"
#include "bq/skills/Skills.h"
#include "bq/world/BlockRegistry.h"
#include "bq/worldgen/Dungeon.h"
#include "bq/worldgen/StampLibrary.h"
#include "bq/worldgen/WorldGenData.h"

#include <optional>
#include <string>
#include <vector>

namespace bq::vfs
{
class Vfs;
}

namespace bq
{

struct GameContent
{
    GameConfig config;
    std::vector<BlockDef> blocks;
    ItemDatabase items;      // assets:/data/items/**.json (materials, parts, gear, items, affixes, recipes)
    CombatDatabase combat;   // assets:/data/{classes,abilities,statuses,creatures} (Stage 4)
    BlockRegistry blockRegistry;
    WorldGenData worldgen;   // assets:/data/worldgen/{world,biomes}.json
    StampLibrary stamps;     // assets:/stamps/**/*.stamp.json
    DungeonDatabase dungeons; // assets:/data/dungeons (Stage 5; room stamps live in assets:/stamps/dungeon)
    model::AppearanceCatalog appearance; // assets:/data/appearance/layers.json (layered player/mob faces)
    QuestDatabase quests;    // assets:/data/quests (docs/QUESTS.md)
    HintDatabase hints;      // assets:/data/hints (Stage 17 milestone 6, docs/HINTS.md)
    SkillDatabase skills;    // assets:/data/skills/skills.json (Stage 10, docs/SKILLS.md)
    FishingDatabase fishing; // assets:/data/fishing/*.json (Stage 15 milestone 10, docs/SKILLS.md#fishing)
    FactionDatabase factions; // assets:/data/factions/factions.json (Stage 11, docs/FACTIONS.md)
    DialogueDatabase dialogue; // assets:/data/dialogue (Stage 11, docs/DIALOGUE.md)
    RumorDatabase rumors;      // assets:/data/rumors (Stage 11, docs/DIALOGUE.md#rumors)
    AchievementDatabase achievements; // assets:/data/achievements (Stage 15 milestone 11, docs/ACHIEVEMENTS.md)
    NameRules names;           // assets:/data/names/blocked.txt and the NPCs' (Stage 16 milestone 11, docs/MODERATION.md#names)
    NpcMarketData npcMarket;   // assets:/data/market/npc_market.json (Stage 13 milestone 10; none: an empty basket)
    // Hash over every file under assets:/data and assets:/stamps, in path order. The server
    // rejects clients whose hash differs so both sides generate the same world from the same data.
    u64 contentHash = 0;
    size_t dataFileCount = 0;
};

// Stage 11 (docs/FACTIONS.md#what-reputation-unlocks): the faction whose standing sets a vendor's
// prices and locks: its own `faction`, else its creature's ("" for none).
std::string vendorFaction(const GameContent& content, const VendorDef& vendor);
// Stage 13 milestone 4: why a vendor with standing_pays is refused ("" = fine): its faction must
// keep a standing, and even at the best tier its best rate plus that tier's discount must be at
// most 1 and below markup x (1 - the discount), so buying and selling back never makes gold.
std::string standingPaysError(const GameContent& content, const VendorDef& vendor);
// Stage 15 milestone 1 (docs/DUNGEONS.md#dungeon-data): what a dungeon names must fit together.
// Its boss is a boss creature that its boss rooms spawn; its rewards are loot tables; its script
// is there; its rooms' creatures are near its level; an overworld stamp leads into it; and every
// dungeon_entry zone names a dungeon. "" when it all fits. vfs may be null (no script check).
std::string dungeonContentError(const GameContent& content, const DungeonDatabase& dungeons, const vfs::Vfs* vfs);
// Stage 15 milestone 5 (docs/COMBAT.md#rare-creatures): a rare's biomes exist, and its unique's
// affix is a `unique` affix allowed in its slot, with known focuses. "" when it all fits.
std::string rareContentError(const GameContent& content);
// Stage 15 milestone 11 (docs/ACHIEVEMENTS.md#data): what an achievement's `of` names exists
// (a creature, dungeon, quest, item or skill, or a tag its kind knows) and stat targets are
// reachable. "" when it all fits.
std::string achievementContentError(const GameContent& content);
// How far a dungeon's creatures may sit from its level: rooms level-2..level+3, boss level..level+5.
inline constexpr int kDungeonMobBelow = 2, kDungeonMobAbove = 3, kDungeonBossAbove = 5;

// Returns nullopt (with `error`) if game.json is missing or any definition file is invalid.
std::optional<GameContent> loadGameContent(const vfs::Vfs& vfs, std::string* error = nullptr);

} // namespace bq
