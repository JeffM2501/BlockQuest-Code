#pragma once
// Data-driven definitions loaded from assets/data/*.json. Stage 0 covers loading + validation;
// gameplay use arrives in later stages. See docs/SCHEMAS.md.
#include "bq/core/DayClock.h"
#include "bq/core/Types.h"
#include "bq/schema/Voxel.h"

#include <array>
#include <map>
#include <optional>
#include <string>
#include <vector>
#include <string_view>
#include <vector>

namespace bq
{

// ---- game.json --------------------------------------------------------------------
struct NetworkConfig
{
    float aoiRadius = 128.0f;          // metres: players see entities within this
    u32 snapshotBudgetBytes = 1100;    // entity-update bytes per client per tick
    u8 streamRadiusMax = 12;           // chunk columns streamed around a player (cap)
    u8 simRadius = 2;                  // columns the server keeps loaded (and hashes) around a player
    u32 streamBudgetBytes = 4096;      // chunk-stream bytes per client per tick
    double auditIntervalSeconds = 1.0; // per client: re-hash one random streamed column
    u32 spawnRadius = 6;               // players spawn spread around world spawn
};

// Pass/fail targets for scripts/run_load_test.ps1 (Stage 2 Definition of Done).
struct LoadTestTargets
{
    double tickAvgMs = 10.0;
    double tickMaxMs = 250.0; // Stage 17: the slowest tick of a whole run, everyone joining at once included
    double tickP99Ms = 25.0;
    double downKBps = 32.0;  // per player, steady state
    double upKBps = 4.0;
    double clientFrameP99Ms = 16.7;
};

struct GameConfig
{
    std::string name = "BlockQuest";
    u32 protocolVersion = 1;
    u16 defaultPort = 27015;
    u32 maxPlayers = 128;
    u32 tickRate = 20;
    u64 worldSeed = 0;
    NetworkConfig network;
    LoadTestTargets loadTest;
    std::string playerModel = "humanoid"; // Stage 7: assets:/models/<id>.bqmodel for every player
    double breathSeconds = 10.0;          // air under water before drowning starts (WATER.md)
    // Where new characters appear (game.json "start"; Stage 17, docs/TOWNS.md#where-new-characters-start).
    struct StartConfig
    {
        bool inTown = false;     // "place": "town" = the inn of the nearest walled town, "origin" = world spawn
        double reach = 8192.0;   // metres from the origin a town is looked for
    } start;
    DayClock day;                         // game.json "day": { "minutes", "start_hour" } (docs/TOWNS.md)
    // Stamina spent moving (game.json "stamina"; docs/CLIMBING.md). Per second, before the
    // sprint_cost / climb_cost stats; regeneration pauses while paying.
    struct StaminaConfig
    {
        double sprintPerSecond = 6.0;
        double climbPerSecond = 12.0;  // moving on a wall
        double hangPerSecond = 6.0;    // holding still on a wall
        double recoverFraction = 0.2;  // exhausted (at 0) until stamina is back to this share of max
    } stamina;
    // Wandering mobs (game.json "wandering_mobs"; docs/AI_AND_NAVIGATION.md): creatures from the
    // biome's mob table that spawn near players, roam, and are removed when nobody is near.
    struct WanderingConfig
    {
        double perPlayer = 6.0;    // wanderers near one player at most (times the biome's mob density)
        double spawnMin = 28.0;    // metres from the player: never closer (out of sight, roughly)
        double spawnMax = 64.0;    // ... and never further
        double despawn = 112.0;    // removed when no player is this close (and it isn't fighting)
        double interval = 6.0;     // seconds between spawn attempts per player (randomised +-50 %)
        double townMargin = 48.0;  // metres around a town's square where none spawn
        double roam = 12.0;        // metres a wanderer walks per leg
        double caveDepth = 8.0;    // a player this far under the surface counts as in a cave
    } wandering;
    // Personal bank (game.json "bank"; Stage 9): every character starts with two tabs of 36
    // slots; each price buys the next tab, so two prices allow four tabs (the most there are).
    std::vector<u64> bankTabPrices{500, 2500};
    // Gear durability (game.json "durability"; Stage 9): every death takes death_loss points (of
    // 100) from each equipped piece; at 0 it is broken and counts for nothing until repaired at a
    // smith for value x lost share x repair_rate gold. Off: gear never wears.
    struct DurabilityConfig
    {
        bool enabled = true;
        int deathLoss = 10;       // 0..100
        double repairRate = 0.25; // 0..10
    } durability;
    // Caravans (game.json "travel"; Stage 10, docs/WORLD_MAP_AND_TRAVEL.md#caravans): a Caravan
    // Master stands at every town's arrival point; a trip to a visited town costs base_fee plus
    // fee_per_100m for every started 100 m (straight line), at most max_fee.
    struct TravelConfig
    {
        std::string master = "caravan_master"; // the creature (npc, caravan) put in every town
        u32 baseFee = 5;
        u32 feePer100m = 1;
        u32 maxFee = 250;
    } travel;
    // Priests (game.json "priests"; Stage 11, docs/FACTIONS.md#priests): a creature with `heals`
    // restores health and mana and clears harmful statuses, free, once per cooldown per player.
    struct PriestConfig
    {
        double cooldownSeconds = 60.0; // 0..3600
    } priests;
    // Rumors (game.json "rumors"; Stage 11, docs/DIALOGUE.md#rumors): a player overhears at most
    // one per cooldown, within `range` metres of townsfolk, a tavern or a market.
    struct RumorConfig
    {
        double cooldownSeconds = 180.0; // 0..3600
        double range = 8.0;             // 1..32 m
    } rumors;
    // Bounty boards (game.json "bounties"; Stage 11, docs/QUESTS.md#bounty-contracts): each board
    // posts min..max of its contracts, picked anew every rotation_minutes of real time.
    struct BountyConfig
    {
        double rotationMinutes = 24.0; // 1..10080; default: one game day
        int minPosted = 3, maxPosted = 5; // 1..12, min <= max
    } bounties;
    // The Artificer (game.json "artificer"; Stage 11, docs/ITEMS_AND_CRAFTING.md#rolled-gear): the
    // item one commission costs.
    struct ArtificerConfig
    {
        std::string voucher = "artificer_voucher"; // must be an item
    } artificer;
    // Companies (game.json "companies"; Stage 12, docs/SOCIAL.md#companies): chartered at a
    // registrar (a dialogue's "charter" answer) for charter_cost gold, up to max_members each.
    // What each rank may do (game.json "companies.ranks", keyed officer / member / initiate; the
    // Leader may do everything). Withdrawals are per real day, -1 = no limit (milestone 10).
    struct CompanyRankPerms
    {
        bool invite = false, kick = false, promote = false, motd = false, notes = false, hall = false;
        i64 withdrawGold = 0, withdrawItems = 0;
    };
    struct CompanyConfig
    {
        u64 charterCost = 100;  // 0..1000000 gold
        int maxMembers = 100;   // 2..500
        // Milestone 9: company halls. The down payment covers the first rent period.
        u64 hallDown = 500;     // 0..1000000 gold
        u64 hallRent = 100;     // 0..1000000 gold, every rentDays
        int rentDays = 7;       // 1..90 real days
        int vaultTabs = 2;      // milestone 10: the company vault's tabs of 36 (1..4)
        // By rank, Leader first (net::CompanyRank). kick, promote and notes reach lower ranks only.
        std::array<CompanyRankPerms, 4> ranks{CompanyRankPerms{true, true, true, true, true, true, -1, -1},
            CompanyRankPerms{true, true, true, true, true, false, -1, -1}, CompanyRankPerms{false, false, false, false, false, false, 200, 5},
            CompanyRankPerms{}};
    } companies;
    // Resets at a Guildmaster (game.json "classes"; Stage 14 milestone 2,
    // docs/CLASSES_AND_ABILITIES.md#talents): gold × level for talents only, for talents and the
    // tier 3 choice, or for everything from tier 2. Each reset within respec_window seconds of the
    // first doubles the next.
    struct ClassesConfig
    {
        u64 respecTalents = 5;   // 0..100000 gold a level
        u64 respecSpec = 20;     // 0..100000
        u64 respecAll = 40;      // 0..100000
        i64 respecWindow = 86400; // 0..2592000 s (0: never doubles)
        u64 respecCost(int kind, int level, int resetsInWindow) const; // kind 0 talents, 1 + tier 3, 2 all
    } classes;
    // The player market (game.json "market"; Stage 13, docs/SOCIAL.md#the-market). A Broker
    // listing costs fee_per_day of its price for each day it runs (at least fee_min), not refunded;
    // a sale pays the seller the price less cut. Listings run 1, 3 or 7 days.
    struct MarketConfig
    {
        double feePerDay = 0.01;  // 0..0.2
        u64 feeMin = 1;           // 0..1000 gold
        double cut = 0.05;        // 0..0.5
        int defaultDays = 3;      // one of days
        std::vector<int> days{1, 3, 7}; // 1..30 each, 1-8 of them
        int maxListings = 20;     // per character, 1..200
        u64 maxPrice = 10000000;  // 1..1000000000 gold
        // Bazaar stalls ("stall_rent", "stall_max_days", "stall_slots", "stall_cut"; milestone 7,
        // docs/SOCIAL.md#bazaar-stalls): rent a day, paid ahead up to max days; goods on a stall;
        // the cut of a stall sale.
        u64 stallRent = 40;       // 0..100000 gold a day
        int stallMaxDays = 7;     // 1..30
        int stallSlots = 12;      // 1..24
        double stallCut = 0.02;   // 0..0.5
        // Consignment ("consign_cut", "consign_days", "consign_max"; milestone 9): the Consigner's
        // cut of a sale, how long goods stay, and how many one character leaves in one town.
        double consignCut = 0.15; // 0..0.5
        int consignDays = 7;      // 1..30
        int consignMax = 10;      // 1..50
        // Rate limits ("search_burst", "search_every", "list_burst", "list_every"; milestone 13,
        // docs/SOCIAL.md#market-limits): searches (and recent prices) and listings (at a Broker, a
        // stall or a Consigner) each draw on an allowance of burst that refills one every `every`
        // seconds.
        int searchBurst = 5;      // 1..100
        double searchEvery = 1.0; // 0..60 seconds
        int listBurst = 10;       // 1..200
        double listEvery = 2.0;   // 0..600 seconds
        // The NPC market ("npc"; milestone 10, docs/SOCIAL.md#the-npc-market): every `interval`
        // seconds the Merchant Guild posts basket goods at Brokers, at sell_min..sell_max x the
        // reference price, for list_days, at most max_lots of an item at once; and buys player
        // listings of basket goods at or below buy_max x it, spending at most daily_gold a day.
        // The reference price starts at ref_start x an item's value, then is the median of its
        // newest ref_sales sales, within ref_min..ref_max x its value.
        struct Npc
        {
            bool enabled = true;
            int interval = 600;           // 10..86400 seconds
            u64 dailyGold = 5000;         // 0..10000000
            int listDays = 3;             // 1..30
            int maxLots = 3;              // 1..20
            std::string seller = "Merchant Guild"; // 1..32 letters
            double sellMin = 0.9, sellMax = 1.3; // 0.1..10, min <= max
            double buyMax = 0.8;          // 0..10, below sell_min
            double refStart = 1.5, refMin = 0.5, refMax = 3.0; // 0.1..100, min <= start <= max
            int refSales = 20;            // 1..100
        } npc;
    } market;
    // Shifts (game.json "shifts"; Stage 11, docs/TOWNS.md#shifts-and-routines): day staff hold the
    // service posts from day_start, night staff from night_start; off duty, day staff spend the
    // evening at the tavern until tavern_until, then go home. A handover that takes longer than
    // handover_limit_seconds puts the incoming staff at the post.
    struct ShiftConfig
    {
        double dayStart = 6.0, nightStart = 18.0, tavernUntil = 22.0; // hours, 0..24
        double handoverLimitSeconds = 90.0;
    } shifts;
    // Shared harvest nodes (game.json "gathering"; Stage 10, docs/SKILLS.md#shared-nodes): the
    // first harvest leaves a node standing for shared_seconds; everyone may harvest it once in that
    // time, then it turns into its depleted block and starts to regrow. A node's own
    // gather.shared_seconds overrides it; 0 = depleted at the first harvest.
    struct GatheringConfig
    {
        float sharedSeconds = 60.0f; // 0..3600
    } gathering;
    // Base player stats before equipment (game.json "player_stats").
    std::map<std::string, double> playerStats{{"move_speed", 1.0}, {"jump_power", 1.0}, {"gather_speed", 1.0},
        {"light_radius", 0.0}, {"max_health", 100.0}, {"damage", 1.0},
        {"armor", 0.0}, {"attack_speed", 1.0},
                                              // Stage 4 combat.
        {"max_stamina", 100.0}, {"max_mana", 100.0}, {"stamina_regen", 12.0},
        {"mana_regen", 3.0}, {"spell_power", 0.0}, {"healing_power", 0.0},
        {"crit_chance", 0.05}, {"block_power", 0.4}, {"ward", 0.0},
        // Multipliers on the stamina movement costs (docs/CLIMBING.md); clamped to 0.1 .. 3.
        {"sprint_cost", 1.0}, {"climb_cost", 1.0},
        // Stage 14: shortens damage over time (0..0.6 counts; docs/CLASSES_AND_ABILITIES.md).
        {"dot_resist", 0.0}};
};

// ---- blocks/*.json ----------------------------------------------------------------
// How a block is drawn. Cube blocks use the voxel shape bits (full/partial/ramp/corner) and hide
// their neighbours' faces; Post blocks are small centred props (torch, campfire) that hide nothing.
// Liquid blocks (water) are drawn translucent in their own pass; the voxel's shape says the level:
// Full = a source, Partial 75 / 50 / 25 % = flowing water 1, 2 or 3 cells from its feed (WATER.md).
// Model: drawn as a model (`BlockDef::model`) instead of faces; see ENGINEERING_GUIDE 5.1, "Model blocks".
// Foliage: non-cube organic leaf cluster (tapered, jittered puff); never solid or harvest-blocking.
enum class BlockRender : u8 { None, Cube, Post, Cross, Liquid, Model, Foliage };

// Texture faces (world space). Slope = the angled face of ramps/corners; Cross = plant sprites.
enum class TextureFace : u8 { East = 0, West = 1, Top = 2, Bottom = 3, South = 4, North = 5, Slope = 6, Cross = 7 };
inline constexpr int kTextureFaces = 8;

struct BlockLight
{
    float color[3] = {1.0f, 0.8f, 0.5f}; // linear RGB
    float radius = 8.0f;                 // metres; no light beyond this
    float intensity = 1.0f;
    float flicker = 0.0f;                // 0 = steady, 1 = strong campfire flicker
};

struct BlockParticles
{
    std::string effect;                   // VFX effect id (assets/vfx/*.json), e.g. "block.campfire"
    float offset[3] = {0.0f, 0.5f, 0.0f}; // offset from cell floor centre (0.5, 0.0, 0.5) in metres
};

// Gatherable node (Stage 3): hold E on the block to harvest it. The node turns into `depleted`
// and grows back after `regrowSeconds` (server-side timer).
struct GatherDrop
{
    std::string item;
    u32 min = 1, max = 1;
    float chance = 1.0f;
};
struct GatherDef
{
    std::vector<GatherDrop> drops;
    float seconds = 1.5f;          // base time with gather_speed 1
    std::string depleted = "air";  // block the node becomes
    float regrowSeconds = 120.0f;  // 0 = never grows back
    std::string tool;              // tool kind that halves the time ("pick", "axe"); "" = none
    bool toolRequired = false;     // without the tool the node can't be gathered
    float sharedSeconds = -1.0f;   // Stage 10: how long it stays after the first harvest (< 0: game.json gathering.shared_seconds; 0: not shared)
    std::string skill;             // Stage 10 (docs/SKILLS.md): the skill a harvest trains ("" = none)
    u32 xp = 0;                    // ... and by how much
    int minLevel = 1;              // ... and the level it needs (Stage 10 milestone 7)
    // Optional model drawn on each exposed face while the block is unharvested (ore pieces
    // sticking out; ENGINEERING_GUIDE.md 5.1, "Node models"): assets:/models/<model>.bqmodel, authored
    // standing on a top face. Harvesting swaps the block for `depleted`, which takes it away.
    std::string model;
};
// Loot container (Stage 3): use (E) to roll `table` (assets:/data/loot/<table>.json) into the
// player's bag; the block becomes `opened` and refills after `refillSeconds`.
struct LootSourceDef
{
    std::string table;
    std::string opened;
    float refillSeconds = 600.0f;
};

// E swaps the block for `to` (a gate opening and closing). With revertSeconds > 0 it swaps back
// by itself that long after, once nobody stands in the cell.
struct BlockToggle
{
    std::string to;
    float revertSeconds = 0.0f;
    std::string hint; // the E prompt: "open the gate"
};

struct BlockDef
{
    MaterialId id = 0;
    std::string name;
    bool solid = true;           // collides with players/creatures
    bool allowPartial = true;    // may appear as partial-height block
    bool allowRamp = true;       // may appear as ramp / corner ramp
    u32 debugColor = 0xFF00FFFF; // RGBA, 0xRRGGBBAA, until textures exist
    float tintNoise = 0.08f;     // per-voxel brightness variation (0..0.5)
    BlockRender render = BlockRender::Cube;
    float postWidth = 0.2f, postHeight = 0.7f; // metres, for BlockRender::Post
    std::optional<BlockLight> light;           // emissive blocks become point lights
    std::optional<BlockParticles> particles;   // looping particle effect on placed blocks
    // render "model": the model (path under assets/models without ".bqmodel"), standing on the
    // cell's floor and facing north (-Z) when the voxel's orientation is North; it turns with it.
    // `connectModel` is drawn toward each side (N/E/S/W) whose neighbour is a model block of the
    // same `connectGroup`, or, with connectSolid, a full solid cube: fence rails, wall runs. A
    // `connect` without a model (a gate) only joins the group: its neighbours reach it.
    std::string model;
    std::string connectModel;
    std::string connectGroup;
    bool connectSolid = true;
    // Texture ids per face (path under assets/textures/blocks without ".png"); empty = no texture,
    // the block renders with debug_color. Resolved from the `textures` keys (most specific wins).
    std::array<std::string, kTextureFaces> faceTextures;
    bool replaceable = false;    // decoration (grass, flowers): raycasts pass through, props replace it
    bool climbable = false;      // players can climb its side faces for stamina (docs/CLIMBING.md); solid only
    int flowRange = 3;           // render "liquid": max horizontal cells flowing liquid spreads from its feed (0..3)
    float contactDamage = 0.0f;  // exact environmental damage per second dealt to players and creatures touching it
    std::optional<GatherDef> gather;
    std::optional<LootSourceDef> loot;
    std::optional<BlockToggle> toggle;
    bool hasTextures() const
    {
        for (const auto& t : faceTextures)
            if (!t.empty()) return true;
        return false;
    }
};

// Resolve a `textures` object ({ "all", "sides", "top", "bottom", "north"... , "slope" }) into
// per-face ids. Returns an error string for unknown keys or non-string values.
std::string resolveFaceTextures(const std::vector<std::pair<std::string, std::string>>& keys,
    std::array<std::string, kTextureFaces>& out);

// Equipment slots (gear templates live in bq/items/ItemData.h).
enum class EquipSlot : u8 { None, Weapon, Offhand, Helm, Chest, Legs, Boots, Ring, Amulet };

template <class T>
struct ParseResult
{
    std::vector<T> items;
    std::vector<std::string> errors;
    bool ok() const { return errors.empty(); }
};

std::optional<GameConfig> parseGameConfig(std::string_view jsonText, std::string* error = nullptr);
ParseResult<BlockDef> parseBlockDefs(std::string_view jsonText);

std::optional<EquipSlot> equipSlotFromString(std::string_view s);
// "#RRGGBB" or "#RRGGBBAA" -> 0xRRGGBBAA.
std::optional<u32> parseColor(std::string_view s);

} // namespace bq
