// GameServer, Stage 3 gameplay: player actions (inventory, crafting), inventory / stats /
// appearance replication, and the server Lua API. See docs/ITEMS_AND_CRAFTING.md and
// docs/SCRIPTING.md.
#include "bq/sim/GameServer.h"

#include "bq/core/Hash.h"
#include "bq/core/Log.h"
#include "bq/items/Crafting.h"
#include "bq/script/ScriptHost.h"
#include "bq/vfs/Vfs.h"

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <sol/sol.hpp>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <fstream>
#include <sstream>

namespace bq::sim
{

namespace
{

constexpr i32 kStationReach = 4; // blocks: a recipe's station must be this close

net::ActionResult fail(const net::PlayerAction& a, std::string msg) { return {a.requestId, false, std::move(msg)}; }
net::ActionResult done(const net::PlayerAction& a, std::string msg = {}) { return {a.requestId, true, std::move(msg)}; }

} // namespace

std::vector<ItemStack> demoStarterKit()
{
    // Placeables first, so the default action bar lists them in this order.
    return {{"workbench", {}, 1}, {"forge", {}, 1}, {"runeforge", {}, 1}, {"campfire_kit", {}, 2},
        {"lantern_kit", {}, 2}, {"alchemy_table", {}, 1},
        {"oak_log", {}, 16}, {"pine_log", {}, 8}, {"iron_ore", {}, 24}, {"copper_ore", {}, 12},
        {"coal", {}, 32}, {"clay", {}, 8}, {"hide", {}, 8}, {"flax", {}, 6},
        {"amethyst_shard", {}, 8}, {"sapphire", {}, 2}, {"ruby", {}, 2},
        {"rune_swift", {}, 1}, {"rune_glowing", {}, 1},
        {"minor_healing_potion", {}, 5}, {"linen_bandage", {}, 5}, {"cooked_meat", {}, 5}, // Stage 9 consumables
        {"raw_meat", {}, 4}, {"apple", {}, 4}, {"wildflower", {}, 8}, {"clay_vial", {}, 4}};
}

void GameServer::initGameplay()
{
    if (!m_cfg.vfs) return;
    m_scripts = std::make_unique<script::ScriptHost>(*m_cfg.vfs);
    m_scripts->setKnownEvents(gameEventNames());
    m_scripts->setRandomSeed(m_cfg.host.worldSeed ^ 0x5C819u);
    bindScriptApi();
    bindCombatApi();
    bindDungeonApi();
    bindQuestApi();
    bindAchievementApi(); // Stage 15
    bindQuestEventApi();
    bindCommunityApi();
    bindMarketApi();
    const size_t loaded = loadScripts().first;
    if (m_cfg.scriptHotReload) m_scripts->enableHotReload("assets:/scripts", true); // off the tick thread
    size_t handlers = 0;
    for (const auto& e : gameEventNames()) handlers += m_scripts->handlerCount(e);
    BQ_LOG_INFO("server", "scripts: {} loaded, {} event handlers{}", loaded, handlers, m_cfg.scriptHotReload ? ", hot reload on" : "");
}

// Every gameplay script, at the start and on a moderator's /reload (each replaces its old self).
std::pair<size_t, size_t> GameServer::loadScripts()
{
    size_t loaded = 0, failed = 0;
    m_scripts->forgetModules();
    auto files = m_cfg.vfs->list("assets:/scripts");
    std::sort(files.begin(), files.end());
    for (const auto& f : files)
    {
        if (!f.ends_with(".lua") || f.find("/scripts/client/") != std::string::npos || f.find("/scripts/lib/") != std::string::npos) continue;
        ++(m_scripts->loadScript(f) ? loaded : failed);
    }
    return {loaded, failed};
}

GameServer::Player* GameServer::playerByEntity(net::NetId id)
{
    auto it = m_byEntity.find(id);
    if (it == m_byEntity.end()) return nullptr;
    auto p = m_players.find(it->second);
    return p == m_players.end() ? nullptr : &p->second;
}

const Inventory* GameServer::inventoryOf(net::NetId id) const { return const_cast<GameServer*>(this)->inventoryOf(id); }

double GameServer::threatOn(net::NetId creature, net::NetId attacker) const
{
    const Creature* c = m_reg.try_get<Creature>(entityOf(creature));
    if (!c) return 0.0;
    const auto it = c->threat.find(attacker);
    return it == c->threat.end() ? 0.0 : it->second;
}
Inventory* GameServer::inventoryOf(net::NetId id)
{
    Player* p = playerByEntity(id);
    return p ? &p->inv : nullptr;
}
const StatMap* GameServer::statsOf(net::NetId id) const
{
    Player* p = const_cast<GameServer*>(this)->playerByEntity(id);
    return p ? &p->stats : nullptr;
}
const ActionBar* GameServer::actionBarOf(net::NetId id) const
{
    Player* p = const_cast<GameServer*>(this)->playerByEntity(id);
    return p ? &p->bar : nullptr;
}

void GameServer::message(Player& p, std::string text) { p.pendingMessages.push_back(std::move(text)); }

void GameServer::bindScriptApi()
{
    sol::state& lua = m_scripts->lua();
    sol::table bq = lua["bq"];
    const ItemDatabase& db = m_content.items;

    // bq.player(id) -> { id, name, x, y, z, stats = {...} } or nil
    bq.set_function("player", [this](sol::this_state s, double id) -> sol::object
    {
        sol::state_view L(s);
        Player* p = playerByEntity(static_cast<net::NetId>(id));
        if (!p) return sol::make_object(L, sol::lua_nil);
        sol::table t = L.create_table();
        t["id"] = p->id;
        t["name"] = p->name;
        t["x"] = p->sim.state.position.x;
        t["y"] = p->sim.state.position.y;
        t["z"] = p->sim.state.position.z;
        sol::table st = L.create_table();
        for (const auto& [k, v] : p->stats) st[k] = v;
        t["stats"] = st;
        return t;
    });
    // bq.give(id, item, n [, variant]) -> leftover that didn't fit
    bq.set_function("give", [this, &db](double id, const std::string& item, double n, sol::optional<std::string> variant) -> double
    {
        Player* p = playerByEntity(static_cast<net::NetId>(id));
        if (!p) throw sol::error("bq.give: no player " + std::to_string(static_cast<long long>(id)));
        const std::string var = variant.value_or("");
        const bool known = var.empty() ? db.item(item) != nullptr : (db.part(item) && db.material(var));
        if (!known) throw sol::error("bq.give: unknown item '" + item + (var.empty() ? "" : ":" + var) + "'");
        if (n < 1 || n > 10000) throw sol::error("bq.give: count must be 1..10000");
        return static_cast<double>(p->inv.add({item, var, static_cast<u32>(n)}, db));
    });
    // bq.take(id, item, n) -> true if exactly n were removed
    bq.set_function("take", [this](double id, const std::string& item, double n) -> bool
    {
        Player* p = playerByEntity(static_cast<net::NetId>(id));
        return p && n >= 1 && p->inv.take(item, {}, static_cast<u32>(n));
    });
    bq.set_function("count", [this](double id, const std::string& item) -> double
    {
        Player* p = playerByEntity(static_cast<net::NetId>(id));
        return p ? static_cast<double>(p->inv.count(item)) : 0.0;
    });
    // bq.hasAffix(id, affix) -> number of equipped pieces carrying it
    bq.set_function("hasAffix", [this](double id, const std::string& affix) -> double
    {
        Player* p = playerByEntity(static_cast<net::NetId>(id));
        if (!p) return 0.0;
        double n = 0;
        for (const GearInstance* g : p->inv.equipped()) n += static_cast<double>(std::count(g->affixes.begin(), g->affixes.end(), affix));
        return n;
    });
    // bq.wearing(id) -> number of pieces put on (Stage 17)
    bq.set_function("wearing", [this](double id) -> double
    {
        const Player* p = playerByEntity(static_cast<net::NetId>(id));
        return p ? static_cast<double>(p->inv.equipped().size()) : 0.0;
    });
    bq.set_function("message", [this](double id, const std::string& text)
    {
        if (Player* p = playerByEntity(static_cast<net::NetId>(id))) message(*p, text.substr(0, 256));
    });
    // bq.item(id) -> read-only item data { id, name, category, max_stack } or nil
    bq.set_function("item", [&db](sol::this_state s, const std::string& id) -> sol::object
    {
        sol::state_view L(s);
        const StackItemDef* d = db.item(id);
        if (!d) return sol::make_object(L, sol::lua_nil);
        sol::table t = L.create_table();
        t["id"] = d->id;
        t["name"] = d->name;
        t["category"] = nameOf(d->category);
        t["max_stack"] = d->maxStack;
        return t;
    });
}

void GameServer::initPlayerItems(Player& p)
{
    p.params = m_simCfg.params;
    p.stationsPending = m_cfg.spawnStations;
    for (const auto& s : m_cfg.starterKit) p.inv.add(s, m_content.items);
    if (m_cfg.demoGear)
    {
        // A full set in one of three material schemes, so crowds show the appearance variety.
        static const char* kMetals[] = {"iron", "copper", "steel"};
        static const char* kGems[] = {"ruby", "sapphire", "amethyst"};
        const int k = static_cast<int>(p.id % 3);
        const std::string metal = kMetals[k], gem = kGems[k];
        auto gear = [&](const char* id, std::vector<GearPartInstance> parts, std::vector<std::string> affixes = {})
        {
            GearInstance g;
            g.uid = m_nextGearUid++;
            g.gear = id;
            g.parts = std::move(parts);
            g.affixes = std::move(affixes);
            g.upgrade = k;
            return g;
        };
        Inventory& inv = p.inv;
        inv.set(kEquipBase + 0, gear("sword", {{"blade", "blade", metal}, {"hilt", "hilt", "oak"}, {"guard", "guard", metal}}));
        inv.set(kEquipBase + 1, gear("shield", {{"face", "shield_face", k == 1 ? "oak" : metal}, {"rim", "rim", metal}}));
        inv.set(kEquipBase + 2, gear("helm", {{"shell", "helm_shell", k == 1 ? "leather" : metal}}));
        inv.set(kEquipBase + 3, gear("chestplate", {{"plate", "chest_plate", metal}}));
        inv.set(kEquipBase + 4, gear("greaves", {{"guards", "leg_guards", k == 2 ? "linen" : "leather"}}));
        inv.set(kEquipBase + 5, gear("boots", {{"soles", "boot_soles", "leather"}}, {"swift"}));
        inv.set(kEquipBase + 6, gear("ring", {{"band", "band", metal}, {"gem", "gem_setting", gem}}));
        inv.set(kEquipBase + 8, gear("amulet", {{"chain", "chain", metal}, {"pendant", "pendant", gem}}, k == 2 ? std::vector<std::string>{"glowing"} : std::vector<std::string>{}));
        // Stage 14: every class's weapon in the bag, and four of each set's seal (a 4-piece set from the Artificer).
        inv.addGear(gear("dagger", {{"blade", "dagger_blade", metal}, {"hilt", "hilt", "oak"}}));
        inv.addGear(gear("bow", {{"limbs", "bow_limbs", "oak"}, {"string", "bowstring", "linen"}}));
        inv.addGear(gear("staff", {{"shaft", "staff_shaft", "oak"}}));
        inv.addGear(gear("fishing_rod", {{"pole", "fishing_pole", "oak"}, {"line", "bowstring", "linen"}})); // Stage 15
        for (const char* seal : {"vigilant_seal", "magus_seal", "devout_seal", "shadow_seal"}) inv.add({seal, {}, 4}, m_content.items);
    }
    p.statsDirty = true;
    p.inventorySent = false;
    loadCharacter(p); // after the starter kit: a new character's bar lists the props it carries
    applyStartChoice(p); // Stage 16: the create screen's class and look, on the first entry
}

bool GameServer::nearStation(const Player& p, const std::string& block, i32 reach) const
{
    if (reach <= 0) reach = kStationReach;
    if (block.empty()) return true;
    const auto id = m_content.blockRegistry.find(block);
    if (!id) return false;
    const glm::vec3 c = p.sim.state.position + glm::vec3(0.0f, 1.0f, 0.0f);
    const i32 cx = floorToInt(c.x), cy = floorToInt(c.y), cz = floorToInt(c.z);
    for (i32 y = cy - reach; y <= cy + reach; ++y)
        for (i32 z = cz - reach; z <= cz + reach; ++z)
            for (i32 x = cx - reach; x <= cx + reach; ++x)
                if (realmOf(p).world->voxelAt(x, y, z).material() == *id) return true;
    return false;
}

void GameServer::handleAction(Player& p, const net::PlayerAction& a)
{
    // Milestone 13: an invite or a request someone else must answer draws on the player's allowance.
    const bool request = a.kind == net::ActionKind::PartyInvite || a.kind == net::ActionKind::DuelRequest ||
        a.kind == net::ActionKind::CompanyInvite || a.kind == net::ActionKind::TradeRequest;
    if (request && !socialAllowance(p))
    {
        m_host.send(p.clientId, net::Channel::Control, net::encode(net::ActionResult{a.requestId, false, kSlowDown}), true);
        return;
    }
    net::ActionResult r = runAction(p, a);
    if (request && r.ok) p.socialTokens -= 1.0;
    // Stage 14: dealing with the world or someone in it ends hiding.
    if (r.ok)
        switch (a.kind)
        {
            case net::ActionKind::GatherStart:
            case net::ActionKind::UseBlock:
            case net::ActionKind::LootCreature:
            case net::ActionKind::LootTake:
            case net::ActionKind::LootAll:
            case net::ActionKind::PlaceProp:
            case net::ActionKind::PickupProp:
            case net::ActionKind::Talk:
            case net::ActionKind::Bind:
            case net::ActionKind::TradeRequest:
            case net::ActionKind::DuelRequest:
            case net::ActionKind::VendorOpen:
            case net::ActionKind::BankOpen:
            case net::ActionKind::CaravanOpen:
            case net::ActionKind::PriestHeal:
            case net::ActionKind::CompanyVaultOpen:
            case net::ActionKind::MarketOpen:
            case net::ActionKind::BazaarOpen:
            case net::ActionKind::ConsignOpen: breakHidden(p.id); break;
            default: break;
        }
    if (!r.ok) BQ_LOG_DEBUG("server", "{}: {} failed: {}", p.name, net::nameOf(a.kind), r.message);
    m_host.send(p.clientId, net::Channel::Control, net::encode(r), true);
}

net::ActionResult GameServer::runAction(Player& p, const net::PlayerAction& a)
{
    const ItemDatabase& db = m_content.items;
    Inventory& inv = p.inv;
    auto crafted = [&](const std::string& item, const std::string& recipe, const std::string& station, const char* kind)
    {
        m_events.emit(GameEvent::OnItemCrafted, {{"player", static_cast<double>(p.id)}, {"item", item}, {"recipe", recipe}, {"station", station}, {"kind", std::string(kind)}});
        questProgress(p, ObjectiveKind::Craft, item, 1);
        achieve(p, "craft", item);
    };
    auto needStation = [&](const std::string& block) -> std::string
    {
        if (nearStation(p, block)) return {};
        const auto id = m_content.blockRegistry.find(block);
        return "needs " + stationPhrase(id ? block : std::string()) + " within " + std::to_string(kStationReach) + " blocks";
    };

    // Stage 11 (docs/FACTIONS.md#what-reputation-unlocks): an npc whose faction you're Hostile with
    // won't talk, trade, bank, bind or carry you.
    switch (a.kind)
    {
        case net::ActionKind::Talk:
        case net::ActionKind::VendorOpen:
        case net::ActionKind::VendorBuy:
        case net::ActionKind::VendorSell:
        case net::ActionKind::VendorBuyback:
        case net::ActionKind::VendorRepair:
        case net::ActionKind::BankOpen:
        case net::ActionKind::Bind:
        case net::ActionKind::CaravanOpen:
        case net::ActionKind::PriestHeal:
        case net::ActionKind::DialogueChoose:
        case net::ActionKind::Commission:
            if (const std::string why = serviceRefusal(p, static_cast<net::NetId>(a.intAt(0))); !why.empty()) return fail(a, why);
            break;
        default: break;
    }

    switch (a.kind)
    {
        case net::ActionKind::Move:
        {
            auto e = inv.move(a.intAt(0, -1), a.intAt(1, -1), static_cast<u32>(std::max(0, a.intAt(2))), db);
            return e.empty() ? done(a) : fail(a, e);
        }
        case net::ActionKind::Equip:
        {
            const int ref = a.intAt(0, -1);
            const GearInstance* g = Inventory::valid(ref) ? inv.gearAt(ref) : nullptr;
            const GearDef* def = g ? db.gear(g->gear) : nullptr;
            if (auto e = inv.equip(ref, db); !e.empty()) return fail(a, e);
            if (def) m_events.emit(GameEvent::OnItemEquipped, {{"player", static_cast<double>(p.id)}, {"gear", def->id}});
            return done(a);
        }
        case net::ActionKind::Unequip:
        {
            auto e = inv.unequip(a.intAt(0, -1));
            return e.empty() ? done(a) : fail(a, e);
        }
        case net::ActionKind::Discard:
        {
            const int ref = a.intAt(0, -1);
            if (!Inventory::valid(ref)) return fail(a, "invalid slot");
            SlotContent& c = inv.at(ref);
            if (auto* s = std::get_if<ItemStack>(&c); s && a.intAt(1) > 0 && static_cast<u32>(a.intAt(1)) < s->count)
            {
                ItemStack keep = *s;
                keep.count -= static_cast<u32>(a.intAt(1));
                inv.set(ref, keep);
            }
            else
            {
                if (std::holds_alternative<std::monostate>(c)) return fail(a, "nothing there");
                inv.set(ref, std::monostate{});
            }
            return done(a);
        }
        case net::ActionKind::Refine:
        {
            const RecipeDef* r = db.recipe(a.strAt(0));
            if (!r) return fail(a, "unknown recipe");
            if (!knowsRecipe(p, *r)) return fail(a, "You don't know how to make " + r->name + " (learn it from a recipe scroll)"); // Stage 10
            if (auto e = needStation(r->station); !e.empty()) return fail(a, e);
            if (auto e = skillGate(p, r->skill, r->minLevel); !e.empty()) return fail(a, e); // Stage 10 (docs/SKILLS.md)
            // Add-ins (Stage 10; docs/ITEMS_AND_CRAFTING.md#add-ins): strs after the recipe id.
            std::vector<const RecipeDef::AddIn*> addIns;
            for (size_t i = 1; i < a.strs.size(); ++i)
            {
                const RecipeDef::AddIn* in = r->addIn(a.strs[i]);
                if (!in) return fail(a, db.displayName(a.strs[i]) + " can't go into " + r->name);
                if (std::find(addIns.begin(), addIns.end(), in) != addIns.end()) return fail(a, "the same add-in twice");
                addIns.push_back(in);
            }
            if (static_cast<int>(addIns.size()) > r->addInSlots)
                return fail(a, r->name + " takes " + (r->addInSlots == 0 ? std::string("no add-ins") : "at most " + std::to_string(r->addInSlots) + " add-in" + (r->addInSlots == 1 ? "" : "s")));
            const int qty = std::clamp(a.intAt(0, 1), 1, 999);
            Inventory probe = inv;
            for (int i = 0; i < qty; ++i)
            {
                auto pr = refine(probe, db, *r, addIns);
                if (!pr.ok) return fail(a, pr.error);
            }
            std::string produced;
            int bonusCount = 0;
            for (int i = 0; i < qty; ++i)
            {
                auto res = refine(inv, db, *r, addIns);
                if (!res.ok) return fail(a, res.error);
                produced = res.produced;
                crafted(r->outputs.front().item, r->id, r->station, "refine");
                if (rollPerk(m_content.skills.yieldChance(skillAbove(p, r->skill, r->minLevel))))
                {
                    Inventory check = inv;
                    if (check.add({r->outputs.front().item, {}, 1}, db) == 0)
                    {
                        bool fitsRest = true;
                        for (int rem = i + 1; rem < qty && fitsRest; ++rem)
                            fitsRest = refine(check, db, *r, addIns).ok;
                        if (fitsRest && inv.add({r->outputs.front().item, {}, 1}, db) == 0) ++bonusCount;
                    }
                }
                awardSkill(p, r->skill, r->xp, r->minLevel);
            }
            if (qty == 1)
            {
                const std::string extra = bonusCount > 0 ? " (+1 " + db.displayName(r->outputs.front().item) + ")" : "";
                return done(a, "Crafted " + produced + extra);
            }
            const u32 totalMade = r->outputs.front().count * static_cast<u32>(qty);
            const std::string extra = bonusCount > 0 ? " (+" + std::to_string(bonusCount) + " " + db.displayName(r->outputs.front().item) + ")" : "";
            return done(a, "Crafted " + std::to_string(totalMade) + " x " + produced + extra);
        }
        case net::ActionKind::CraftPart:
        {
            if (auto e = needStation("workbench"); !e.empty()) return fail(a, e);
            // Stage 10 (docs/SKILLS.md): the material's skill and the level its tier needs.
            const MaterialDef* m = db.material(a.strAt(1));
            const SkillDef* s = m ? m_content.skills.partSkill(nameOf(m->category)) : nullptr;
            const int need = m ? m_content.skills.tierLevel(m->tier) : 1;
            if (s)
                if (auto e = skillGate(p, s->id, need); !e.empty()) return fail(a, e);
            const int qty = std::clamp(a.intAt(0, 1), 1, 999);
            Inventory probe = inv;
            for (int i = 0; i < qty; ++i)
            {
                auto pr = craftPart(probe, db, a.strAt(0), a.strAt(1));
                if (!pr.ok) return fail(a, pr.error);
            }
            std::string produced;
            int bonusCount = 0;
            for (int i = 0; i < qty; ++i)
            {
                auto res = craftPart(inv, db, a.strAt(0), a.strAt(1));
                if (!res.ok) return fail(a, res.error);
                produced = res.produced;
                crafted(a.strAt(0), "part", "workbench", "part");
                if (s)
                {
                    if (rollPerk(m_content.skills.yieldChance(skillAbove(p, s->id, need))))
                    {
                        Inventory check = inv;
                        if (check.add({a.strAt(0), a.strAt(1), 1}, db) == 0)
                        {
                            bool fitsRest = true;
                            for (int rem = i + 1; rem < qty && fitsRest; ++rem)
                                fitsRest = craftPart(check, db, a.strAt(0), a.strAt(1)).ok;
                            if (fitsRest && inv.add({a.strAt(0), a.strAt(1), 1}, db) == 0) ++bonusCount;
                        }
                    }
                    awardSkill(p, s->id, m_content.skills.partXpPerTier() * static_cast<u32>(std::max(1, m->tier)), need);
                }
            }
            if (qty == 1) return done(a, "Crafted " + produced + (bonusCount > 0 ? " (+1)" : ""));
            return done(a, "Crafted " + std::to_string(qty) + " x " + produced + (bonusCount > 0 ? " (+" + std::to_string(bonusCount) + ")" : ""));
        }
        case net::ActionKind::Assemble:
        {
            if (auto e = needStation("workbench"); !e.empty()) return fail(a, e);
            const GearDef* gd = db.gear(a.strAt(0));
            std::vector<int> partSlots = a.ints;
            int qty = 1;
            if (gd && a.ints.size() == gd->parts.size() + 1)
            {
                qty = std::clamp(a.ints.back(), 1, kInventorySlots);
                partSlots.pop_back();
            }
            Inventory probe = inv;
            for (int i = 0; i < qty; ++i)
            {
                auto pr = assemble(probe, db, a.strAt(0), partSlots, m_nextGearUid + static_cast<u64>(i), 0);
                if (!pr.ok) return fail(a, pr.error);
            }
            // Stage 10 perk (docs/SKILLS.md): skilled in the first part's material, the gear may
            // come out a masterwork, already +1.
            const SkillDef* mwSkill = nullptr;
            int mwTierLevel = 1;
            if (gd && !partSlots.empty() && Inventory::isBag(partSlots.front()))
                if (const auto* st = std::get_if<ItemStack>(&inv.at(partSlots.front())))
                    if (const MaterialDef* m = db.material(st->variant))
                    {
                        mwSkill = m_content.skills.partSkill(nameOf(m->category));
                        mwTierLevel = m_content.skills.tierLevel(m->tier);
                    }
            std::string produced;
            int masterworks = 0;
            for (int i = 0; i < qty; ++i)
            {
                const bool masterwork = mwSkill && rollPerk(m_content.skills.masterworkChance(skillAbove(p, mwSkill->id, mwTierLevel)));
                auto res = assemble(inv, db, a.strAt(0), partSlots, m_nextGearUid, masterwork ? 1 : 0);
                if (!res.ok) return fail(a, res.error);
                ++m_nextGearUid;
                if (masterwork) ++masterworks;
                produced = res.produced;
                crafted(a.strAt(0), "assemble", "workbench", "assemble");
            }
            if (qty == 1) return done(a, "Assembled " + produced + (masterworks > 0 ? " - a masterwork (+1)" : ""));
            return done(a, "Assembled " + std::to_string(qty) + " x " + produced + (masterworks > 0 ? " (" + std::to_string(masterworks) + " masterwork)" : ""));
        }
        case net::ActionKind::Upgrade:
        {
            if (auto e = needStation("forge"); !e.empty()) return fail(a, e);
            const int ref = a.intAt(0, -1);
            const auto& award = m_content.skills.upgradeAward();
            const int need = m_content.skills.upgradeLevel(inv.gearAt(ref) ? inv.gearAt(ref)->upgrade + 1 : 1); // Stage 10 (docs/SKILLS.md)
            if (inv.gearAt(ref) && inv.gearAt(ref)->upgrade < kMaxUpgrade)
                if (auto e = skillGate(p, award.skill, need); !e.empty()) return fail(a, e);
            auto res = upgrade(inv, db, ref);
            if (!res.ok) return fail(a, res.error);
            if (const GearInstance* g = inv.gearAt(ref)) crafted(g->gear, "upgrade", "forge", "upgrade");
            awardSkill(p, award.skill, award.xp, need);
            return done(a, "Upgraded to " + res.produced);
        }
        case net::ActionKind::Affix:
        {
            if (auto e = needStation("runeforge"); !e.empty()) return fail(a, e);
            const int ref = a.intAt(0, -1);
            auto res = applyAffix(inv, db, ref, a.intAt(1, -1));
            if (!res.ok) return fail(a, res.error);
            if (const GearInstance* g = inv.gearAt(ref)) crafted(g->gear, "affix", "runeforge", "affix");
            awardSkill(p, m_content.skills.affixAward().skill, m_content.skills.affixAward().xp);
            return done(a, "Applied " + res.produced);
        }
        case net::ActionKind::SetBarSlot:
        {
            const int slot = a.intAt(0, -1);
            if (slot < 0 || slot >= kActionBarSlots) return fail(a, "invalid bar slot");
            const auto kind = barKindFromString(a.strAt(0));
            if (!kind) return fail(a, "invalid bar entry");
            BarSlot s{*kind, *kind == BarKind::Empty ? std::string() : a.strAt(1)};
            if (auto e = validateBarSlot(s, db, &m_content.combat); !e.empty()) return fail(a, e);
            if (p.bar[static_cast<size_t>(slot)] == s) return done(a);
            p.bar[static_cast<size_t>(slot)] = std::move(s);
            p.barSent = false;
            saveCharacter(p);
            return done(a);
        }
        case net::ActionKind::SwapBarSlots:
        {
            const int x = a.intAt(0, -1), y = a.intAt(1, -1);
            if (x < 0 || y < 0 || x >= kActionBarSlots || y >= kActionBarSlots) return fail(a, "invalid bar slot");
            if (x == y) return done(a);
            std::swap(p.bar[static_cast<size_t>(x)], p.bar[static_cast<size_t>(y)]);
            p.barSent = false;
            saveCharacter(p);
            return done(a);
        }
        case net::ActionKind::Respawn:
        {
            const Combatant* c = combatantOf(p.id);
            if (!c || c->alive()) return fail(a, "You're not dead");
            respawnPlayer(p);
            return done(a);
        }
        case net::ActionKind::SpawnCreature:
        {
            if (!m_cfg.devCommands) return fail(a, "Dev commands are off on this server");
            const CreatureDef* def = m_content.combat.creature(a.strAt(0));
            if (!def) return fail(a, "Unknown creature '" + a.strAt(0) + "'");
            const glm::vec3 at = p.sim.state.position + yawForward(p.sim.yaw) * 4.0f + glm::vec3(0.0f, 0.5f, 0.0f);
            // Stage 15 milestone 14: a world boss rises 15 m ahead as the real thing (announced,
            // scaled, credited), with that spot as its only place until a restart.
            if (def->worldBoss)
            {
                if (!realmOf(p).overworld()) return fail(a, "World bosses rise only in the overworld");
                if (!m_cfg.worldBosses) return fail(a, "World bosses are off on this server");
                if (!debugRiseWorldBossAt(def->id, p.sim.state.position + yawForward(p.sim.yaw) * 15.0f + glm::vec3(0.0f, 0.5f, 0.0f)))
                    return fail(a, def->name + " is already up");
                return done(a, def->name + " rises in a moment");
            }
            spawnCreatureAt(realmOf(p), *def, at, p.sim.yaw + 3.14159265f, -1);
            return done(a, "Spawned " + def->name);
        }
        case net::ActionKind::SetTimeOfDay:
        {
            if (!m_cfg.devCommands) return fail(a, "Dev commands are off on this server");
            const int h = a.intAt(0), mi = a.intAt(1);
            if (h < 0 || h > 23 || mi < 0 || mi > 59) return fail(a, "Time must be 0:00 to 23:59");
            setHourOfDay(static_cast<double>(h) + static_cast<double>(mi) / 60.0);
            return done(a, std::format("It is now {:02}:{:02}", h, mi));
        }
        case net::ActionKind::ReturnToSpawn:
        {
            if (!m_cfg.devCommands) return fail(a, "Dev commands are off on this server");
            const glm::vec3 at = realmSpawn(realm(kOverworld));
            if (realmOf(p).overworld())
                debugTeleport(p.id, at);
            else
                movePlayerToRealm(p, kOverworld, at);
            return done(a, "Back at the spawn point");
        }
        case net::ActionKind::ChooseClass:
        case net::ActionKind::ChooseSpec:
        case net::ActionKind::SetLevel:
        case net::ActionKind::SetNoAggro:
        case net::ActionKind::SetSkill:
        case net::ActionKind::SetReputation:
        case net::ActionKind::DevGold:
        case net::ActionKind::DevMarketTick:
        case net::ActionKind::DevEconomy:
        case net::ActionKind::TalentLearn:
        case net::ActionKind::TalentReset:
        case net::ActionKind::ResetClass:
        case net::ActionKind::SetLook:
            return runCharacterAction(p, a);
        case net::ActionKind::RaidForm: // Stage 15 (docs/SOCIAL.md#raids)
        case net::ActionKind::RaidInvite:
        case net::ActionKind::RaidRespond:
        case net::ActionKind::RaidLeave:
        case net::ActionKind::RaidPromote:
        case net::ActionKind::RaidAssist:
        case net::ActionKind::ReadyCheck:
        case net::ActionKind::ReadyAnswer:
        case net::ActionKind::SetMarker:
            return runRaidAction(p, a);
        case net::ActionKind::FishCast: // Stage 15 (docs/SKILLS.md#fishing)
        case net::ActionKind::FishHook:
        case net::ActionKind::FishReel:
        case net::ActionKind::FishStop:
            return runFishingAction(p, a);
        case net::ActionKind::SetTitle: // Stage 15 (docs/ACHIEVEMENTS.md#titles)
            return setTitle(p, a);
        case net::ActionKind::ViewDistance: // Stage 17 (docs/SETTINGS.md#view-distance)
            realmOf(p).streamer->setRadius(p.clientId, a.intAt(0));
            return {a.requestId, true, {}};
        case net::ActionKind::PartyLootMode: // Stage 15 (docs/SOCIAL.md#loot-modes)
        case net::ActionKind::LootVote:
            return runPartyLootAction(p, a);
        case net::ActionKind::PortalMode: // Stage 15 (docs/DUNGEONS.md#heroic)
        {
            std::string why;
            if (!choosePortalMode(p, a.intAt(0) != 0, &why)) return fail(a, why);
            return {a.requestId, true, {}};
        }
        case net::ActionKind::LeaveInstance:
            if (realmOf(p).overworld()) return {a.requestId, false, "You're not in a dungeon"};
            leaveInstance(p);
            return {a.requestId, true, {}};
        case net::ActionKind::JoinInstance:
        {
            // Party members may follow each other in from anywhere (Stage 6A); Dev servers let anyone.
            Player* target = playerByName(a.strAt(0));
            const bool partyMate = target && p.party && target->party == p.party;
            if (!m_cfg.devCommands && !partyMate) return {a.requestId, false, "You can only join your own party"};
            if (partyMate && !realmOf(p).overworld()) return {a.requestId, false, "Leave this dungeon first"};
            for (auto& [_, other] : m_players)
                if (&other == target && !realmOf(other).overworld())
                {
                    p.returnPos = p.sim.state.position;
                    movePlayerToRealm(p, other.realm, other.sim.state.position);
                    return {a.requestId, true, {}};
                }
            return {a.requestId, false, a.strAt(0) + " isn't in a dungeon"};
        }
        case net::ActionKind::PartyInvite:
        case net::ActionKind::PartyRespond:
        case net::ActionKind::PartyLeave:
        case net::ActionKind::PartyKick:
        case net::ActionKind::PartyPromote:
        case net::ActionKind::DuelRequest:
        case net::ActionKind::DuelRespond:
        case net::ActionKind::DuelForfeit:
            return runSocialAction(p, a);
        case net::ActionKind::FriendAdd:
        case net::ActionKind::FriendRemove:
        case net::ActionKind::IgnoreAdd:
        case net::ActionKind::IgnoreRemove:
            return runFriendAction(p, a);
        case net::ActionKind::WhoQuery:
            return runWhoQuery(p, a);
        case net::ActionKind::MailTake:
        case net::ActionKind::MailRead:
        case net::ActionKind::MailDelete:
        case net::ActionKind::MailReturn:
            return runMailAction(p, a);
        case net::ActionKind::CompanyCharter:
        case net::ActionKind::CompanyInvite:
        case net::ActionKind::CompanyRespond:
        case net::ActionKind::CompanyLeave:
        case net::ActionKind::CompanyKick:
        case net::ActionKind::CompanyDisband:
        case net::ActionKind::CompanyPromote:
        case net::ActionKind::CompanyDemote:
        case net::ActionKind::CompanyLead:
        case net::ActionKind::CompanyNote:
        case net::ActionKind::CompanyMotd:
        case net::ActionKind::CompanyDeposit:
        case net::ActionKind::CompanyLease:
        case net::ActionKind::CompanyRelease:
            return runCompanyAction(p, a);
        case net::ActionKind::TradeRequest:
        case net::ActionKind::TradeRespond:
        case net::ActionKind::TradeOffer:
        case net::ActionKind::TradeAccept:
        case net::ActionKind::TradeCancel:
        case net::ActionKind::VendorOpen:
        case net::ActionKind::VendorBuy:
        case net::ActionKind::VendorSell:
        case net::ActionKind::VendorBuyback:
        case net::ActionKind::VendorRepair:
            return runEconomyAction(p, a);
        case net::ActionKind::MarketOpen:
        case net::ActionKind::MarketSearch:
        case net::ActionKind::MarketList:
        case net::ActionKind::MarketCancel:
        case net::ActionKind::MarketBuy:
        case net::ActionKind::MarketClose:
        case net::ActionKind::MarketPrices:
            return runMarketAction(p, a);
        case net::ActionKind::BazaarOpen:
        case net::ActionKind::StallRent:
        case net::ActionKind::StallRenew:
        case net::ActionKind::StallGiveUp:
        case net::ActionKind::StallStock:
        case net::ActionKind::StallTake:
        case net::ActionKind::StallBuy:
        case net::ActionKind::BazaarClose:
            return runBazaarAction(p, a);
        case net::ActionKind::ConsignOpen:
        case net::ActionKind::ConsignLeave:
        case net::ActionKind::ConsignTake:
        case net::ActionKind::ConsignBuy:
        case net::ActionKind::ConsignClose:
            return runConsignAction(p, a);
        case net::ActionKind::BankOpen:
        case net::ActionKind::BankMove:
        case net::ActionKind::BankBuyTab:
        case net::ActionKind::BankClose:
        case net::ActionKind::BankDeposit:
            return runBankAction(p, a);
        case net::ActionKind::CompanyVaultOpen:
        case net::ActionKind::CompanyVaultMove:
        case net::ActionKind::CompanyWithdraw:
        case net::ActionKind::CompanyVaultClose:
            return runVaultAction(p, a);
        case net::ActionKind::UseItem:
            if (auto r = useRecipeScroll(p, a)) return *r;
            if (auto r = useMount(p, a)) return *r; // Stage 15
            if (auto r = useConsumable(p, a)) return *r;
            return runQuestAction(p, a);
        case net::ActionKind::Bind:
            return runBind(p, a);
        case net::ActionKind::PriestHeal:
            return runPriestHeal(p, a);
        case net::ActionKind::Commission:
            return runCommission(p, a);
        case net::ActionKind::DialogueChoose:
            return runDialogueChoose(p, a);
        case net::ActionKind::CaravanOpen:
        case net::ActionKind::CaravanTravel:
        case net::ActionKind::CaravanClose:
            return runCaravanAction(p, a);
        case net::ActionKind::Talk:
        case net::ActionKind::QuestAccept:
        case net::ActionKind::QuestComplete:
        case net::ActionKind::QuestAbandon:
            return runQuestAction(p, a);
        case net::ActionKind::UseBlock:
            if (auto r = useQuestBlock(p, a)) return *r;
            return runWorldAction(p, a);
        case net::ActionKind::GatherStart:
        case net::ActionKind::GatherStop:
        case net::ActionKind::PlaceProp:
        case net::ActionKind::PickupProp:
            return runWorldAction(p, a);
        case net::ActionKind::LootCreature:
        case net::ActionKind::LootTake:
        case net::ActionKind::LootAll:
        case net::ActionKind::LootClose:
            return runLootAction(p, a);
    }
    return fail(a, "unknown action");
}

void GameServer::syncPlayerItems(Player& p)
{
    const ItemDatabase& db = m_content.items;
    if (!p.inventorySent)
    {
        net::InventoryUpdate full;
        full.full = true;
        for (int i = 0; i < kInventorySlots; ++i)
            if (!std::holds_alternative<std::monostate>(p.inv.at(i))) full.slots.push_back({i, p.inv.at(i)});
        for (int i = 0; i < kEquipSlots; ++i)
            if (!std::holds_alternative<std::monostate>(p.inv.at(kEquipBase + i))) full.slots.push_back({kEquipBase + i, p.inv.at(kEquipBase + i)});
        m_host.send(p.clientId, net::Channel::Control, net::encode(full), true);
        p.inv.takeDirty();
        p.inventorySent = true;
    }
    else if (auto dirty = p.inv.takeDirty(); !dirty.empty())
    {
        p.inventorySaveDirty = true; // any inventory change is saved with the next flush
        net::InventoryUpdate delta;
        for (int ref : dirty)
        {
            delta.slots.push_back({ref, p.inv.at(ref)});
            if (Inventory::isEquip(ref)) p.statsDirty = true;
        }
        m_host.send(p.clientId, net::Channel::Control, net::encode(delta), true);
    }

    if (p.statsDirty)
    {
        p.statsDirty = false;
        p.stats = playerStats(baseStatsFor(p), p.inv, db, m_scripts.get());
        keystoneStats(p, p.stats); // Stage 14 milestone 11
        if (Combatant* c = combatantOf(p.id))
        {
            // Final stats = these + status modifiers; also scales movement and goes to the owner.
            c->baseStats = p.stats;
            const bool fresh = c->statsVersion == ~0u;
            refreshCombatStats(*c, &p);
            if (fresh)
            {
                c->vitals.health = c->vitals.maxHealth;
                c->vitals.stamina = c->vitals.maxStamina;
                c->vitals.mana = c->vitals.maxMana;
            }
        }
        else
        {
            p.params = scaledParams(m_simCfg.params, static_cast<float>(p.stats["move_speed"]), static_cast<float>(p.stats["jump_power"]));
            net::PlayerStats ps;
            for (const auto& [k, v] : p.stats) ps.stats[k] = static_cast<f32>(v);
            m_host.send(p.clientId, net::Channel::Control, net::encode(ps), true);
        }

        auto look = net::appearanceOf(p.id, p.inv, playerGlow(p.inv, db), static_cast<f32>(p.stats["light_radius"]));
        look.look = p.look;
        if (const persist::CompanyRecord* c = companyOf(p.account)) look.tag = c->tag; // Stage 12: on the nameplate
        if (const StatusDef* m = mountOf(p.id)) look.mount = ItemDatabase::hashId(m->id); // Stage 15: riding
        look.title = p.title; // Stage 15: under the name
        look.gm = p.gm;       // Stage 16
        if (look != p.appearanceData || p.appearance.empty())
        {
            p.appearanceData = std::move(look);
            p.appearance = net::encode(p.appearanceData);
            m_host.send(p.clientId, net::Channel::Control, p.appearance, true); // own avatar / UI
            for (auto& [_, other] : m_players)
                if (other.id != p.id && other.view->knows(p.id)) m_host.send(other.clientId, net::Channel::Control, p.appearance, true);
        }
    }
    if (!p.characterSent) sendCharacterState(p);
    if (!p.barSent)
    {
        p.barSent = true;
        m_host.send(p.clientId, net::Channel::Control, net::encode(net::ActionBarState{p.bar}), true);
    }
    for (auto& text : p.pendingMessages) m_host.send(p.clientId, net::Channel::Control, net::encode(net::ServerMessage{std::move(text)}), true);
    p.pendingMessages.clear();
}

} // namespace bq::sim
