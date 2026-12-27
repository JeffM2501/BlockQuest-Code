#include "bq/game/GameContent.h"

#include "bq/core/Hash.h"
#include "bq/core/Log.h"
#include "bq/items/GearRoller.h"
#include "bq/model/Model.h"
#include "bq/vfs/Vfs.h"

#include <algorithm>
#include <format>

namespace bq
{

std::string vendorFaction(const GameContent& content, const VendorDef& vendor)
{
    if (!vendor.faction.empty()) return vendor.faction;
    const CreatureDef* c = content.combat.creature(vendor.creature);
    return c ? c->faction : std::string();
}

std::string standingPaysError(const GameContent& content, const VendorDef& v)
{
    if (!v.standingPays) return {};
    const FactionDef* f = content.factions.find(vendorFaction(content, v));
    if (!f || !f->reputation) return "vendor " + v.id + ": standing_pays needs a faction with reputation";
    double most = 0.0;
    for (const auto& t : content.factions.tiers()) most = std::max(most, t.discount);
    const double pays = std::max({v.sellRate, v.preferRate, v.bulk ? v.bulk->sellRate : 0.0}) + most;
    if (pays > 1.0 || v.markup * (1.0 - most) <= pays)
        return "vendor " + v.id + ": with standing_pays, its best rate plus the largest standing discount must be at most 1 and below markup x (1 - that discount)";
    return {};
}

std::string dungeonContentError(const GameContent& content, const DungeonDatabase& dungeons, const vfs::Vfs* vfs)
{
    for (const DungeonDef& d : dungeons.dungeons())
    {
        const std::string what = "dungeon " + d.id + ": ";
        const CreatureDef* boss = content.combat.creature(d.boss);
        if (!boss) return what + "boss '" + d.boss + "' names no creature";
        if (!boss->boss) return what + "boss '" + d.boss + "' is not a boss creature (\"boss\": true)";
        if (boss->level < d.level || boss->level > d.level + kDungeonBossAbove)
            return what + std::format("the boss is level {}; a level {} dungeon's boss must be {} to {}", boss->level, d.level, d.level, d.level + kDungeonBossAbove);
        for (const auto& t : d.rewards)
            if (!content.items.lootTable(t)) return what + "reward '" + t + "' names no loot table";
        for (const auto& t : d.heroicRewards)
            if (!content.items.lootTable(t)) return what + "Heroic reward '" + t + "' names no loot table";
        if (vfs && !d.script.empty() && !vfs->exists(d.script)) return what + "script '" + d.script + "' not found";
        if (vfs && !d.onGenerateScript.empty() && !vfs->exists(d.onGenerateScript))
            return what + "on_generate_script '" + d.onGenerateScript + "' not found";
        bool bossSpawned = false;
        for (const auto& [role, rooms] : d.pool)
            for (const auto& roomId : rooms)
            {
                const CookedStamp* s = content.stamps.find(roomId);
                if (!s) continue; // DungeonDatabase::validate names it
                for (const auto& m : s->meta.markers)
                {
                    if (m.type != StampMarkerType::MobSpawn) continue;
                    const SpawnTableDef* t = content.combat.spawnTable(m.tag);
                    if (!t) continue; // the mob_spawn check names it
                    for (const auto& e : t->entries)
                    {
                        const CreatureDef* c = content.combat.creature(e.creature);
                        if (!c) continue;
                        if (c->id == d.boss)
                        {
                            bossSpawned |= role == "boss";
                            continue;
                        }
                        if (c->level < d.level - kDungeonMobBelow || c->level > d.level + kDungeonMobAbove)
                            return what + std::format("room '{}' spawns {} (level {}); a level {} dungeon's creatures must be {} to {}", roomId, c->id, c->level, d.level, d.level - kDungeonMobBelow, d.level + kDungeonMobAbove);
                    }
                }
            }
        if (!bossSpawned) return what + "no boss room spawns its boss '" + d.boss + "' (a mob_spawn whose spawn table has it)";
        bool entrance = false;
        for (const auto& s : content.stamps.stamps())
            if (s.meta.isStandalonePoi() && s.meta.placement.weight > 0.0f)
                for (const auto& z : s.meta.zones) entrance |= z.type == StampZoneType::DungeonEntry && z.tag == d.id;
        if (!entrance) return what + "no overworld stamp has a dungeon_entry zone for it, so nothing leads in";
    }
    for (const auto& s : content.stamps.stamps())
        for (const auto& z : s.meta.zones)
            if (z.type == StampZoneType::DungeonEntry && !dungeons.find(z.tag))
                return "stamp " + s.meta.id + ": dungeon_entry zone names no dungeon '" + z.tag + "'";
    return {};
}

std::string achievementContentError(const GameContent& content)
{
    const auto& items = content.items;
    for (const auto& d : content.achievements.all())
    {
        const std::string what = "achievement " + d.id + ": ";
        for (const auto& o : d.of)
        {
            bool ok = false;
            if (d.kind == "kill") ok = content.combat.creature(o) || o == "rare" || o == "boss" || o == "elite" || o == "world_boss";
            else if (d.kind == "dungeon") ok = content.dungeons.find(o) || o == "heroic";
            else if (d.kind == "world_boss")
            {
                const CreatureDef* c = content.combat.creature(o);
                ok = c && c->worldBoss;
            }
            else if (d.kind == "quest") ok = content.quests.find(o) || o == "bounty";
            else if (d.kind == "fish") ok = items.item(o) || o == "rare";
            else if (d.kind == "gather" || d.kind == "craft") ok = items.item(o) || items.gear(o) || items.part(o);
            else if (d.kind == "skill") ok = content.skills.find(o) != nullptr;
            if (!ok) return what + "'" + o + "' is nothing a " + d.kind + " achievement can count";
        }
        if (d.kind == "level" && d.n > static_cast<u32>(content.combat.progression().levelCap)) return what + "n is above the level cap";
        if (d.kind == "skill" && d.n > static_cast<u32>(std::max(1, content.skills.maxLevel()))) return what + "n is above the skills' max level";
    }
    return {};
}

std::string rareContentError(const GameContent& content)
{
    for (const auto& c : content.combat.creatures()) // Stage 15 world bosses (docs/COMBAT.md#world-bosses)
    {
        if (!c.worldBoss) continue;
        const std::string what = "creature " + c.id + ": world_boss: ";
        if (std::none_of(content.worldgen.biomes.begin(), content.worldgen.biomes.end(), [&](const BiomeDef& d)
        { return d.name == c.worldBoss->biome; }))
            return what + "biome '" + c.worldBoss->biome + "' is not a biome";
        if (!c.boss || c.rare || c.npc || c.dummy) return what + "it must be a boss, and not rare, an npc or a dummy";
        if (c.loot.empty() || !content.items.lootTable(c.loot)) return what + "it needs a loot table (each fighter rolls it)";
        if (c.leashRadius > c.worldBoss->arena) return what + "its leash_radius is past its arena";
    }
    for (const auto& c : content.combat.creatures())
    {
        if (!c.rare) continue;
        const RareDef& r = *c.rare;
        const std::string what = "creature " + c.id + ": rare: ";
        for (const auto& b : r.biomes)
            if (std::none_of(content.worldgen.biomes.begin(), content.worldgen.biomes.end(), [&](const BiomeDef& d)
            { return d.name == b; }))
                return what + "biome '" + b + "' is not a biome";
        if (c.npc || c.boss || c.dummy) return what + "an npc, boss or dummy can't be rare";
        if (r.uniqueAffix.empty()) continue;
        const AffixDef* a = content.items.affix(r.uniqueAffix);
        if (!a) return what + "unique affix '" + r.uniqueAffix + "' is not an affix";
        if (!a->unique) return what + "unique affix '" + r.uniqueAffix + "' needs \"unique\": true";
        const auto slot = equipSlotFromString(r.uniqueSlot);
        if (!slot || std::find(kRollSlots.begin(), kRollSlots.end(), *slot) == kRollSlots.end())
            return what + "unique slot '" + r.uniqueSlot + "' is not a gear slot";
        if (!a->slots.empty() && std::find(a->slots.begin(), a->slots.end(), *slot) == a->slots.end())
            return what + "unique affix '" + r.uniqueAffix + "' is not allowed in " + r.uniqueSlot;
        if (r.uniqueFocus.empty() || r.uniqueFocus.size() > 2) return what + "unique needs one or two focuses";
        for (const auto& f : r.uniqueFocus)
            if (!gearFocusFromString(f)) return what + "unique focus '" + f + "' is not a focus";
    }
    return {};
}

std::optional<GameContent> loadGameContent(const vfs::Vfs& vfs, std::string* error)
{
    auto fail = [&](std::string msg) -> std::optional<GameContent>
    {
        if (error) *error = std::move(msg);
        return std::nullopt;
    };

    GameContent content;
    auto gameJson = vfs.readText("assets:/data/game.json");
    if (!gameJson) return fail("missing assets:/data/game.json");
    std::string err;
    auto cfg = parseGameConfig(*gameJson, &err);
    if (!cfg) return fail(err);
    content.config = *cfg;

    for (const auto& path : vfs.list("assets:/data/blocks"))
    {
        if (!path.ends_with(".json")) continue;
        auto res = parseBlockDefs(vfs.readText(path).value_or(""));
        if (!res.ok()) return fail(path + ": " + res.errors.front());
        content.blocks.insert(content.blocks.end(), res.items.begin(), res.items.end());
    }

    content.blockRegistry = BlockRegistry(content.blocks);
    if (!content.items.load(vfs, &content.blockRegistry, &err)) return fail(err);
    if (!content.combat.load(vfs, &content.items, &err)) return fail(err);
    for (const StackItemDef& i : content.items.items()) // Stage 15: a Bridle's status is a mount
        if (i.mount)
            if (const StatusDef* s = content.combat.status(i.mount->status); !s || !s->mount)
                return fail("item '" + i.id + "': mount status '" + i.mount->status + "' is not a status with a mount look");
    for (const StackItemDef& i : content.items.items()) // Stage 9: what a consumable does must exist
        if (i.consumable)
        {
            for (const std::string& s : i.consumable->applyStatus)
                if (!content.combat.status(s)) return fail("item '" + i.id + "': unknown status '" + s + "' in apply_status");
            for (const std::string& s : i.consumable->clearStatus)
                if (s != "harmful" && !content.combat.status(s)) return fail("item '" + i.id + "': unknown status '" + s + "' in clear_status");
            for (const ItemVariant& v : i.variants) // Stage 10 add-in variants
                for (const std::string& s : v.applyStatus)
                    if (!content.combat.status(s)) return fail("item '" + i.id + "': variant '" + v.id + "': unknown status '" + s + "' in apply_status");
        }

    auto worldJson = vfs.readText("assets:/data/worldgen/world.json");
    if (!worldJson) return fail("missing assets:/data/worldgen/world.json");
    auto params = parseGenParams(*worldJson, &err);
    if (!params) return fail(err);
    content.worldgen.params = *params;
    auto biomesJson = vfs.readText("assets:/data/worldgen/biomes.json");
    if (!biomesJson) return fail("missing assets:/data/worldgen/biomes.json");
    auto biomes = parseBiomes(*biomesJson, &err);
    if (!biomes) return fail(err);
    content.worldgen.biomes = std::move(*biomes);
    if (auto featuresJson = vfs.readText("assets:/data/worldgen/features.json"))
        if (!parseFeatures(*featuresJson, content.worldgen, &err)) return fail(err);
    if (!content.worldgen.resolve(content.blockRegistry, &err)) return fail(err);
    if (!content.stamps.load(vfs, content.blockRegistry, &err)) return fail(err);
    if (!content.dungeons.load(vfs, content.stamps, content.blockRegistry, &err)) return fail(err);
    if (!content.worldgen.towns.load(vfs, content.stamps, content.blockRegistry, &err)) return fail(err);
    if (vfs.readText("assets:/data/appearance/layers.json"))
        if (!content.appearance.load(vfs, &err)) return fail(err);
    if (!content.quests.load(vfs, &content.items, &content.combat, &content.blockRegistry, &err, &content.stamps, &content.worldgen.towns)) return fail(err);
    if (!content.hints.load(vfs, content.quests, &err)) return fail(err);
    // Stage 8: a mob_spawn marker whose tag names no spawn table used to spawn nothing, silently.
    for (const auto& s : content.stamps.stamps())
        for (const auto& m : s.meta.markers)
            if (m.type == StampMarkerType::MobSpawn && !content.combat.spawnTable(m.tag))
                return fail("stamp " + s.meta.id + ": mob_spawn tag '" + m.tag + "' names no spawn table (assets:/data/spawns)");
    if (std::string why = dungeonContentError(content, content.dungeons, &vfs); !why.empty()) return fail(std::move(why));
    if (std::string why = rareContentError(content); !why.empty()) return fail(std::move(why));
    // Towns: an npc_anchor names a vendor, an NPC creature that just stands there (guards), or a practice dummy.
    for (const auto& s : content.stamps.stamps())
        for (const auto& m : s.meta.markers)
            if (m.type == StampMarkerType::NpcAnchor && !m.tag.empty() && !content.items.vendor(m.tag))
                if (const CreatureDef* c = content.combat.creature(m.tag); !c || (!c->npc && !c->dummy))
                    return fail("stamp " + s.meta.id + ": npc_anchor tag '" + m.tag + "' names no vendor, no npc creature and no dummy");
    // Factions (docs/FACTIONS.md): every faction a creature names must exist.
    if (!content.factions.load(vfs, &err)) return fail(err);
    for (const auto& c : content.combat.creatures())
        if (!c.faction.empty() && !content.factions.find(c.faction))
            return fail("creature " + c.id + ": faction '" + c.faction + "' names no faction (assets:/data/factions/factions.json)");
        else if (!c.org.empty() && (!content.factions.find(c.org) || !content.factions.find(c.org)->reputation))
            return fail("creature " + c.id + ": org '" + c.org + "' names no faction players have a standing with");
    // Stage 12 milestone 11: a world guild's halls are stamps.
    for (const FactionDef* g : content.factions.guilds())
        for (const auto& h : g->guild->halls)
            if (!content.stamps.find(h)) return fail("faction " + g->id + ": guild hall '" + h + "' is no stamp (assets:/stamps)");
    // What reputation unlocks (milestone 3): vendor factions, tier-locked wares, quests that need a tier.
    for (const auto& v : content.items.vendors())
    {
        if (!v.faction.empty() && !content.factions.find(v.faction)) return fail("vendor " + v.id + ": faction '" + v.faction + "' names no faction");
        const FactionDef* vf = content.factions.find(vendorFaction(content, v));
        for (const auto& e : v.sells)
            if (!e.needsTier.empty())
            {
                if (!vf || !vf->reputation) return fail("vendor " + v.id + ": " + e.id() + " requires a standing, but the vendor's faction has no reputation");
                if (content.factions.tierIndex(e.needsTier) < 0) return fail("vendor " + v.id + ": " + e.id() + " requires '" + e.needsTier + "', no standing tier");
            }
        if (const std::string why = standingPaysError(content, v); !why.empty()) return fail(why);
    }
    {
        std::vector<std::string> errors;
        content.quests.validateFactions(content.factions, errors);
        if (!errors.empty()) return fail(errors.front());
    }
    // NPC dialogue trees (docs/DIALOGUE.md).
    if (!content.dialogue.load(vfs, &content.combat, &content.quests, &content.factions, &content.items, &err)) return fail(err);
    if (!content.rumors.load(vfs, &content.combat, &content.quests, &content.factions, &content.items, &err)) return fail(err);
    // Skills (docs/SKILLS.md): what gather nodes, recipes and material categories name must exist.
    if (!content.skills.load(vfs, &err)) return fail(err);
    if (!content.fishing.load(vfs, &err)) return fail(err);
    if (!content.fishing.empty()) // Stage 15: what a fish table names must exist
    {
        if (!content.skills.find("fishing")) return fail("fishing tables need a fishing skill (assets:/data/skills/skills.json)");
        if (std::none_of(content.items.gearTemplates().begin(), content.items.gearTemplates().end(), [](const GearDef& g)
                { return g.tool == "rod"; }))
            return fail("fishing tables need a gear template with \"tool\": \"rod\"");
        for (const auto& t : content.fishing.tables())
        {
            for (const auto& b : t.biomes)
                if (std::none_of(content.worldgen.biomes.begin(), content.worldgen.biomes.end(), [&](const BiomeDef& d)
                        { return d.name == b; }))
                    return fail("fishing table " + t.id + ": biome '" + b + "' is not a biome");
            for (const auto& c : t.catches)
                if (!c.item.empty() && !content.items.item(c.item)) return fail("fishing table " + t.id + ": unknown item '" + c.item + "'");
        }
    }
    for (const auto& b : content.blocks)
        if (b.gather && !b.gather->skill.empty() && !content.skills.find(b.gather->skill))
            return fail("block " + b.name + ": gather skill '" + b.gather->skill + "' names no skill (assets:/data/skills/skills.json)");
        else if (b.gather && b.gather->minLevel > std::max(1, content.skills.maxLevel()))
            return fail("block " + b.name + ": gather min_level is above the skills' max level");
    for (const auto& s : content.skills.skills())
        for (const auto& m : s.materials)
            if (!materialCategoryFromString(m)) return fail("skills.json: skill " + s.id + ": '" + m + "' is no material category");
    for (const auto& r : content.items.recipes())
        if (!r.skill.empty() && !content.skills.find(r.skill))
            return fail("recipe " + r.id + ": skill '" + r.skill + "' names no skill (assets:/data/skills/skills.json)");
        else if (r.minLevel > std::max(1, content.skills.maxLevel()))
            return fail("recipe " + r.id + ": min_level is above the skills' max level");
    // The NPC market's basket (Stage 13 milestone 10).
    if (auto text = vfs.readText("assets:/data/market/npc_market.json"))
    {
        std::string basketError;
        auto basket = parseNpcMarket(*text, content.items, &basketError);
        if (!basket) return fail(basketError);
        content.npcMarket = std::move(*basket);
    }
    // Caravans (game.json "travel"): the Caravan Master put in every town is a caravan npc.
    if (const CreatureDef* c = content.combat.creature(content.config.travel.master); !c || !c->npc || !c->caravan)
        return fail("game.json: travel.master '" + content.config.travel.master + "' must be a creature with npc and caravan");
    // The Artificer's price (game.json "artificer").
    if (!content.items.item(content.config.artificer.voucher))
        return fail("game.json: artificer.voucher '" + content.config.artificer.voucher + "' names no item");
    // Townsfolk (docs/TOWNS.md): every creature a town type sends walking must be an npc.
    for (const auto& t : content.worldgen.towns.towns())
        for (const auto* list : {&t.folk.pedestrianCreatures, &t.folk.farmWorkerCreatures})
            for (const auto& id : *list)
                if (const CreatureDef* c = content.combat.creature(id); !c || !c->npc)
                    return fail("town " + t.id + ": folk creature '" + id + "' must exist and be an npc");
    // Wandering mobs (biomes.json "mobs"): real, hostile creatures.
    for (const auto& b : content.worldgen.biomes)
        for (const auto* list : {&b.surfaceMobs, &b.caveMobs})
            for (const auto& m : *list)
                if (const CreatureDef* c = content.combat.creature(m.creature); !c || c->npc || c->dummy)
                    return fail("biome " + b.name + ": mob '" + m.creature + "' must be a creature that is not an npc or a dummy");
    for (const auto& v : content.items.vendors())
    {
        const CreatureDef* c = content.combat.creature(v.creature);
        if (!c || !c->npc) return fail("vendor '" + v.id + "': creature '" + v.creature + "' must exist and be an npc");
    }

    if (!content.achievements.load(vfs, &err)) return fail(err);
    if (const std::string why = achievementContentError(content); !why.empty()) return fail(why);

    // Models the data names must load (Stage 7). Clients draw boxes for "" only.
    {
        auto checkModel = [&](const std::string& what, const std::string& id) -> bool
        {
            if (id.empty()) return true;
            const std::string path = "assets:/models/" + id + ".bqmodel";
            auto bytes = vfs.read(path);
            if (!bytes)
            {
                fail(what + ": model '" + id + "' not found (" + path + ")");
                return false;
            }
            auto m = model::readModel(*bytes);
            if (!m.model)
            {
                fail(what + ": model '" + id + "': " + m.error);
                return false;
            }
            return true;
        };
        if (!checkModel("game.json player_model", content.config.playerModel)) return std::nullopt;
        for (const auto& c : content.combat.creatures())
            if (!checkModel("creature " + c.id, c.model)) return std::nullopt;
        for (const auto& p : content.items.parts())
            if (!checkModel("part " + p.id, p.model)) return std::nullopt;
        for (const auto& b : content.blocks)
        {
            if (b.gather && !checkModel("block " + b.name + " gather", b.gather->model)) return std::nullopt;
            if (b.render == BlockRender::Model && !checkModel("block " + b.name, b.model)) return std::nullopt;
            if (!b.connectModel.empty() && !checkModel("block " + b.name + " connect", b.connectModel)) return std::nullopt;
            if (b.toggle && !content.blockRegistry.find(b.toggle->to))
            {
                fail("block " + b.name + ": toggle.to '" + b.toggle->to + "' is not a block");
                return std::nullopt;
            }
        }
    }

    content.names.addBlocked(vfs.readText("assets:/data/names/blocked.txt").value_or(""));
    for (const auto& c : content.combat.creatures()) content.names.reserve(c.name);
    for (const auto& v : content.items.vendors()) content.names.reserve(v.name);

    u64 h = fnv1a64(std::string_view("bq-content-v2"));
    for (const char* root : {"assets:/data", "assets:/stamps"})
    {
        for (const auto& path : vfs.list(root))
        {
            auto bytes = vfs.read(path);
            if (!bytes) continue;
            h = fnv1a64(path, h);
            h = fnv1a64(*bytes, h);
            ++content.dataFileCount;
        }
    }
    content.contentHash = h;

    BQ_LOG_INFO("content", "loaded '{}': {} blocks, {} items, {} biomes, {} stamps, {} files hashed, hash {:016x}",
        content.config.name, content.blocks.size(), content.items.items().size() + content.items.parts().size() + content.items.gearTemplates().size(),
        content.worldgen.biomes.size(),
        content.stamps.stamps().size(), content.dataFileCount, content.contentHash);
    return content;
}

} // namespace bq
