// GameServer characters: class, specialization, level and XP, the abilities they grant
// (docs/CLASSES_AND_ABILITIES.md), and saving them with their inventory, gold and position to the
// game database (Stage 6A, docs/PERSISTENCE.md).
#include "bq/sim/GameServer.h"

#include "bq/sim/AuditDetail.h"
#include "bq/core/Log.h"
#include "bq/core/Sha256.h"
#include "bq/persist/IoThread.h"
#include "bq/items/Crafting.h"
#include "bq/script/ScriptHost.h"
#include "bq/items/GearRoller.h"
#include "bq/worldgen/TownPlanner.h"

#include <glm/geometric.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <ctime>
#include <format>
#include <cctype>
#include <fstream>
#include <sstream>

namespace bq::sim
{

namespace
{

net::ActionResult fail(const net::PlayerAction& a, std::string msg) { return {a.requestId, false, std::move(msg)}; }
net::ActionResult done(const net::PlayerAction& a, std::string msg = {}) { return {a.requestId, true, std::move(msg)}; }

// Weapon basic attacks every character knows.
constexpr const char* kBasics[] = {"strike", "shoot", "bolt", "recall"}; // recall: Stage 10
constexpr float kBindRange = 5.0f; // as far as talking to them

} // namespace

// What goes on a fresh bar: known abilities, minus weapon basics for weapons not equipped.
static std::vector<const AbilityDef*> barAbilities(const std::vector<const AbilityDef*>& known, const Inventory& inv, const ItemDatabase& items)
{
    std::vector<const AbilityDef*> out;
    for (const AbilityDef* a : known)
    {
        if (!a->effect.empty()) continue; // Stage 10: recall stays in the ability list (K) until the player drags it to the bar
        // The basic attacks (strike, shoot, bolt) are what Auto Attack does: no buttons of their own.
        if (a->id == "strike" || a->id == "shoot" || a->id == "bolt") continue;
        (void)inv;
        (void)items;
        out.push_back(a);
    }
    return out;
}

// ---- persistence (docs/PERSISTENCE.md) --------------------------------------------------------

void GameServer::openDatabase()
{
    if (m_cfg.dataDir.empty()) return;
    const auto file = m_cfg.dataDir / "game.db";
    const auto legacy = m_cfg.legacyCharacterDir;
    bool migrated = false;
    m_io = std::make_unique<persist::IoThread>(file, [&](persist::Database& db)
    {
        migrated = persist::store::migrate(db);
        if (!migrated) {
            db.close();
            return;
        }
        if (!legacy.empty() && !persist::store::meta(db, "imported_stage4")) {
            persist::store::importJsonCharacters(db, legacy);
            persist::store::setMeta(db, "imported_stage4", "1");
        } });
    m_dbRead = std::make_unique<persist::Database>();
    if (!m_io->ok() || !migrated || !m_dbRead->open(file))
    {
        BQ_LOG_ERROR("server", "game database {} unusable: progress will NOT be saved", file.generic_string());
        m_io.reset();
        m_dbRead.reset();
        return;
    }
    for (auto& a : persist::store::loadAccounts(*m_dbRead)) m_accounts[a.key] = std::move(a);
    loadModeration(); // Stage 16 milestone 8
    // Stage 16 milestone 4: classes and looks chosen for characters not yet played.
    if (const auto j = nlohmann::json::parse(persist::store::meta(*m_dbRead, "start_choices").value_or("{}"), nullptr, false); j.is_object())
        for (const auto& [key, v] : j.items())
        {
            if (!m_accounts.contains(key) || !v.is_object()) continue;
            StartChoice c;
            c.cls = v.value("class", std::string());
            if (!m_content.appearance.empty()) c.look = m_content.appearance.deserializeLookJson(v.value("look", std::string()));
            m_startChoices[key] = std::move(c);
        }
    // Stage 16 milestone 3: deleted characters past their 30 days go for good.
    m_io->post([](persist::Database& db)
    {
        if (const int n = persist::store::purgeDeletedCharacters(db, static_cast<i64>(std::time(nullptr))))
            BQ_LOG_INFO("server", "{} deleted character(s) past keeping removed", n);
    });
    // Parties from the last run (Stage 6B): everyone is offline until they log in again, and they
    // have kRestoredPartyKeep to do so.
    for (auto& sp : persist::store::loadParties(*m_dbRead))
    {
        Party party;
        party.id = sp.id;
        party.leader = sp.leader;
        party.restored = true;
        for (auto& [acc, display] : sp.members)
        {
            party.members.push_back(acc);
            party.names[acc] = display;
            party.offlineSince[acc] = kRestoredPartyKeep - kOfflinePartyKeep; // expires kRestoredPartyKeep after start
        }
        m_nextParty = std::max(m_nextParty, sp.id + 1);
        m_parties[party.id] = std::move(party);
    }
    if (!m_parties.empty()) BQ_LOG_INFO("server", "{} saved part{} restored", m_parties.size(), m_parties.size() == 1 ? "y" : "ies");
    for (auto& sr : persist::store::loadRaids(*m_dbRead)) // Stage 16 milestone 12: the raids over them
    {
        Raid raid;
        raid.id = sr.id;
        raid.leader = sr.leader;
        raid.assistants.insert(sr.assistants.begin(), sr.assistants.end());
        raid.leaderUntil = -1.0;
        for (const u32 pid : sr.parties)
            if (const auto it = m_parties.find(pid); it != m_parties.end() && !it->second.raid)
            {
                it->second.raid = raid.id;
                raid.parties.push_back(pid);
            }
        m_nextRaid = std::max(m_nextRaid, raid.id + 1);
        if (!raid.parties.empty()) m_raids[raid.id] = std::move(raid);
    }
    if (!m_raids.empty()) BQ_LOG_INFO("server", "{} saved raid(s) restored", m_raids.size());
    m_loadedTimers = persist::store::loadCreatureTimers(*m_dbRead);
    for (auto& m : persist::store::loadMail(*m_dbRead)) // Stage 12
    {
        m_nextMailId = std::max(m_nextMailId, m.id + 1);
        m_mail[m.id] = std::move(m);
    }
    for (auto& c : persist::store::loadCompanies(*m_dbRead)) // Stage 12
    {
        m_nextCompanyId = std::max(m_nextCompanyId, c.id + 1);
        if (c.members.empty()) continue; // nobody left: it is gone (the next change to it erases it)
        for (const auto& mb : c.members) m_companyOf[mb.account] = c.id;
        m_companies[c.id] = std::move(c);
    }
    if (!m_companies.empty()) BQ_LOG_INFO("server", "{} compan{} restored", m_companies.size(), m_companies.size() == 1 ? "y" : "ies");
    for (auto& s : persist::store::loadShelves(*m_dbRead)) // Stage 13: each goes back to its shop as it spawns
        m_savedShelves[s.place] = std::move(s.items);
    if (!m_savedShelves.empty()) BQ_LOG_INFO("server", "{} pawn shop shel{} restored", m_savedShelves.size(), m_savedShelves.size() == 1 ? "f" : "ves");
    for (auto& l : persist::store::loadListings(*m_dbRead)) // Stage 13: the market
    {
        m_nextListingId = std::max(m_nextListingId, l.id + 1);
        putListing(std::move(l));
    }
    for (auto& s : persist::store::loadSales(*m_dbRead))
    {
        auto& kept = m_sales[s.key];
        kept.push_back(std::move(s));
        while (kept.size() > persist::kSalesKeptPerItem) kept.pop_front();
    }
    if (!m_listings.empty()) BQ_LOG_INFO("server", "{} market listing(s) restored", m_listings.size());
    for (auto& s : persist::store::loadStalls(*m_dbRead)) // milestone 7: merchants return as their stalls wake
        m_stalls[s.place] = std::move(s);
    if (!m_stalls.empty()) BQ_LOG_INFO("server", "{} rented Bazaar stall(s) restored", m_stalls.size());
    u64 next = persist::store::maxGearUid(*m_dbRead) + 1;
    if (auto m = persist::store::meta(*m_dbRead, "next_gear_uid")) next = std::max<u64>(next, std::strtoull(m->c_str(), nullptr, 10));
    m_nextGearUid = std::max(m_nextGearUid, next);
    m_gearUidSaved = m_nextGearUid;
    BQ_LOG_INFO("server", "game database {}: {} account(s)", file.generic_string(), m_accounts.size());
}

std::optional<net::ServerHost::Refusal> GameServer::validateHello(const net::ConnectedClient& c)
{
    const std::string key = persist::foldName(c.name);
    // Stage 13: '#' starts the accounts of NPC sellers (the Merchant Guild, bq.market.post).
    if (npcSeller(key)) return net::ServerHost::Refusal{net::DisconnectReason::NameTaken, std::format("The name {} is kept for the market", c.name)};
    if (m_cfg.auth == AuthMode::Master) return validateMasterLogin(c, key);
    auto it = m_accounts.find(key);
    // Stage 16: a character a Master Server account owns can't be claimed with a key file.
    if (it != m_accounts.end() && !it->second.ownerPlayerId.empty())
        return net::ServerHost::Refusal{net::DisconnectReason::NameTaken, std::format("The name {} belongs to another player", c.name)};
    const bool claimed = it != m_accounts.end() && !it->second.keyHash.empty();
    // The key first: a stranger learns only that the name is taken, not whether its owner is online.
    if (claimed && persist::hashAccountKey(it->second.salt, c.hello.accountKey) != it->second.keyHash)
        return net::ServerHost::Refusal{net::DisconnectReason::NameTaken, std::format("The name {} belongs to another player", c.name)};
    for (const auto& [_, p] : m_players)
        if (p.account == key && !p.leaving()) return net::ServerHost::Refusal{net::DisconnectReason::AlreadyOnline, std::format("{} is already in the world", c.name)};
    if (auto banned = banRefusal("c:" + key, c.address)) return banned; // Stage 16: after the key, before a new name is taken
    if (claimed) return std::nullopt;
    if (it == m_accounts.end()) // Stage 16 milestone 11
        if (const auto why = newNameProblem(c.name)) return net::ServerHost::Refusal{net::DisconnectReason::NameTaken, *why};
    // A new name, or an unclaimed (imported) one: the first key claims it.
    std::array<u8, 16> saltBytes{};
    if (!secureRandomBytes(saltBytes))
        for (u8& b : saltBytes) b = static_cast<u8>(rollCount(0, 255));
    const bool existed = it != m_accounts.end();
    persist::AccountRecord a = existed ? it->second : persist::AccountRecord{key, c.name, {}, {}, 0, 0};
    a.salt = toHex(saltBytes);
    a.keyHash = persist::hashAccountKey(a.salt, c.hello.accountKey);
    a.created = a.created ? a.created : static_cast<i64>(std::time(nullptr));
    m_accounts[key] = a;
    if (m_io) m_io->post([a](persist::Database& db)
    {
        persist::store::upsertAccount(db, a);
    });
    BQ_LOG_INFO("server", "{}: account {}", c.name, existed ? "claimed" : "created");
    audit(existed ? "claimed" : "created", key, {}, auditDetail({{"name", a.display}, {"address", c.address}, {"account", "c:" + key}}));
    return std::nullopt;
}

void GameServer::loadCharacter(Player& p)
{
    const CombatDatabase& cdb = m_content.combat;
    p.barSent = false;
    p.characterSent = false;
    p.account = persist::foldName(p.name);
    std::optional<persist::CharacterRecord> rec;
    if (auto it = m_characters.find(p.account); it != m_characters.end()) rec = it->second;
    else if (m_dbRead) rec = persist::store::loadCharacter(*m_dbRead, p.account);

    std::optional<ActionBar> bar;
    if (rec)
    {
        p.cls = rec->cls;
        p.spec = rec->spec;
        p.level = rec->level;
        p.xp = rec->xp;
        p.gold = rec->gold;
        if (!rec->talentsJson.empty()) // Stage 14 milestone 2: {"t": {id: rank}, "resets": n, "since": unix}
        {
            const auto j = nlohmann::json::parse(rec->talentsJson, nullptr, false);
            if (j.is_object())
            {
                const nlohmann::json learned = j.value("t", nlohmann::json::object()); // kept: items() refers to it
                for (const auto& [id, r] : learned.items())
                    if (r.is_number_integer()) p.talents[id] = r.get<int>();
                p.respecs = std::clamp(j.value("resets", 0), 0, 20);
                p.respecSince = j.value("since", static_cast<i64>(0));
            }
        }
        if (!rec->actionBar.empty()) bar = actionBarFromJson(rec->actionBar, m_content.items, &cdb);
        if (!rec->lookJson.empty() && !m_content.appearance.empty())
            p.look = m_content.appearance.deserializeLookJson(rec->lookJson);
        p.quests.log = QuestLog::fromJson(rec->questsJson, m_content.quests);
        // A character with no place yet (just created, or gone again before the world had loaded)
        // starts like a new one, with the start's bind point (placeNew), unless it has its own.
        const bool placed = rec->hasPosition && std::isfinite(rec->x) && std::isfinite(rec->y) && std::isfinite(rec->z);
        const bool townStart = p.bind.set;
        if (rec->hasBind || placed) p.bind = {rec->hasBind, {rec->bindX, rec->bindY, rec->bindZ}, rec->bindName};
        if (townStart && rec->hasBind && !placed) p.sim.state.position = p.bind.pos;
        p.map.explored.loadCells(rec->explored);
        p.map.explored.loadTowns(rec->townsVisited);
        for (const auto& [skill, xp] : rec->skills)
            if (m_content.skills.find(skill)) p.skills.set.set(skill, std::min(xp, m_content.skills.xpCap()));
        for (const auto& [faction, s] : rec->reputation) // factions the data dropped (or no longer tracks) are forgotten
            if (const FactionDef* f = m_content.factions.find(faction); f && f->reputation && s != 0)
                p.reputation.standing[faction] = m_content.factions.clampStanding(s);
        const i64 day = static_cast<i64>(std::time(nullptr)) / 86400; // Stage 15: Heroic rewards taken today
        for (const auto& [dungeon, d] : rec->heroicLockouts)
            if (d >= day && m_content.dungeons.find(dungeon)) p.heroicDays[dungeon] = d;
        // Stage 15: achievements the data dropped are forgotten.
        for (const auto& sa : rec->achievements)
            if (const AchievementDef* d = m_content.achievements.find(sa.id); d && (sa.progress > 0 || sa.completed > 0))
                p.achievements[sa.id] = {std::min(sa.progress, d->n), sa.completed};
        if (const AchievementDef* t = m_content.achievements.byTitle(rec->title))
            if (auto it = p.achievements.find(t->id); it != p.achievements.end() && it->second.completed) p.title = rec->title;
        // Stage 12: accounts that no longer exist (a fresh database) drop out of the lists.
        for (const auto& acc : rec->friends)
            if (m_accounts.contains(acc) && acc != p.account && p.friends.size() < net::kMaxFriends) p.friends.push_back(acc);
        for (const auto& acc : rec->ignores)
            if (m_accounts.contains(acc) && acc != p.account && p.ignores.size() < net::kMaxIgnores) p.ignores.push_back(acc);
        for (const auto& id : rec->recipes) // recipes the data dropped, or made basic since, are forgotten
            if (const RecipeDef* r = m_content.items.recipe(id); r && !r->basic) p.recipes.learned.insert(id);
        // Stage 10: the recall cooldown keeps running while you're away (saved as a wall-clock time).
        if (const AbilityDef* recall = m_content.combat.ability("recall"))
            if (const i64 left = rec->recallReadyAt - static_cast<i64>(std::time(nullptr)); left > 0)
                p.cooldownUntil[recall] = m_now + static_cast<double>(std::min<i64>(left, static_cast<i64>(recall->cooldown)));
        if (rec->inventorySaved)
        {
            // Saved items replace the starter kit. Anything today's data no longer knows is dropped.
            p.inv = Inventory();
            p.bank = Bank();
            p.bank.setTabs(rec->bankTabs);
            for (const auto& [ref, content] : rec->inventory)
            {
                if (!Inventory::valid(ref) && !p.bank.isBank(ref)) continue;
                if (const auto* st = std::get_if<ItemStack>(&content))
                {
                    if (!m_content.items.item(st->item) && !m_content.items.part(st->item))
                    {
                        BQ_LOG_WARN("server", "{}: dropping unknown saved item '{}'", p.name, st->item);
                        continue;
                    }
                }
                else if (const auto* g = std::get_if<GearInstance>(&content))
                {
                    if (!m_content.items.gear(g->gear))
                    {
                        BQ_LOG_WARN("server", "{}: dropping unknown saved gear '{}'", p.name, g->gear);
                        continue;
                    }
                }
                SlotContent c = content;
                if (auto* g = std::get_if<GearInstance>(&c); g && !m_content.config.durability.enabled)
                    g->durability = kMaxDurability; // durability is off on this server: nothing stays broken
                if (Bank::isBankRef(ref)) p.bank.set(ref, std::move(c));
                else p.inv.set(ref, std::move(c));
            }
            p.inventorySaved = true;
            p.stationsPending = false; // a returning character keeps what it has
        }
        if (placed)
        {
            p.sim.state.position = {rec->x, rec->y, rec->z};
            p.sim.yaw = rec->yaw;
            p.returnPos = p.sim.state.position;
        }
        BQ_LOG_INFO("server", "{}: character loaded ({} {} level {}, {} gold)", p.name, p.cls.empty() ? "no class" : p.cls, p.spec, p.level, p.gold);
    }
    else
    {
        p.level = std::max(1, m_cfg.startLevel);
    }

    // Whatever was saved must still make sense with today's data.
    const ClassDef* c = cdb.cls(p.cls);
    if (!c || c->tier != 1) p.cls.clear(), p.spec.clear();
    // A specialization from older data (Stage 14 replaced them) or off this class's line is forgotten:
    // the character chooses again.
    if (!p.spec.empty() && cdb.lineage(p.cls, p.spec).empty())
    {
        BQ_LOG_INFO("server", "{}: specialization '{}' is no longer offered; it chooses again", p.name, p.spec);
        p.spec.clear();
    }
    p.level = std::clamp(p.level, 1, cdb.progression().levelCap);
    if (!p.talents.empty()) // talents that no longer fit the tree or the level are all given back
    {
        TalentRanks valid = cdb.validTalents(tier2Of(p), p.talents, p.level);
        if (valid != p.talents) BQ_LOG_INFO("server", "{}: talents no longer fit; the points are given back", p.name);
        p.talents = std::move(valid);
    }
    recomputeKnown(p);
    p.bar = bar ? *bar : defaultActionBar(p.inv, m_content.items, barAbilities(p.known, p.inv, m_content.items));
    dropUnknownBarAbilities(p);
    ensureAutoAttack(p.bar); // bars saved before Auto Attack existed get it (placeables on them loaded as empty)
    p.inv.markAllDirty();
    if (!p.look && !m_content.appearance.empty())
        p.look = m_content.appearance.randomLook("humanoid", model::hashAppearanceId(p.account));
    p.props = 0;
    for (const auto& [_, prop] : m_realms.at(kOverworld)->props) p.props += prop.owner == p.name ? 1u : 0u;
    // Every character is written once at join, so the row and its inventory exist from now on.
    p.inventorySaved = true;
    p.saveDirty = p.inventorySaveDirty = true;
}

persist::CharacterRecord GameServer::recordOf(const Player& p) const
{
    persist::CharacterRecord r;
    r.cls = p.cls;
    r.spec = p.spec;
    r.level = p.level;
    r.xp = p.xp;
    r.gold = p.gold;
    // In a dungeon the overworld spot to come back to is saved: instances don't outlive the server.
    const glm::vec3 pos = p.realm == kOverworld ? p.sim.state.position : p.returnPos;
    r.hasPosition = p.settled || p.realm != kOverworld;
    r.x = pos.x;
    r.y = pos.y;
    r.z = pos.z;
    r.yaw = p.sim.yaw;
    r.actionBar = actionBarToJson(p.bar);
    if (!p.talents.empty() || p.respecs > 0)
    {
        nlohmann::json t = nlohmann::json::object();
        for (const auto& [id, rank] : p.talents) t[id] = rank;
        r.talentsJson = nlohmann::json{{"t", t}, {"resets", p.respecs}, {"since", p.respecSince}}.dump();
    }
    if (p.look && !m_content.appearance.empty()) r.lookJson = m_content.appearance.serializeLookJson(*p.look);
    r.questsJson = p.quests.log.toJson();
    r.inventorySaved = p.inventorySaved;
    for (int ref = 0; ref < kInventorySlots; ++ref)
        if (!std::holds_alternative<std::monostate>(p.inv.at(ref))) r.inventory.emplace_back(ref, p.inv.at(ref));
    for (int i = 0; i < kEquipSlots; ++i)
        if (!std::holds_alternative<std::monostate>(p.inv.at(kEquipBase + i))) r.inventory.emplace_back(kEquipBase + i, p.inv.at(kEquipBase + i));
    r.bankTabs = p.bank.tabs();
    r.hasBind = p.bind.set;
    r.bindX = p.bind.pos.x;
    r.bindY = p.bind.pos.y;
    r.bindZ = p.bind.pos.z;
    r.bindName = p.bind.name;
    if (const AbilityDef* recall = m_content.combat.ability("recall"))
        if (auto it = p.cooldownUntil.find(recall); it != p.cooldownUntil.end() && it->second > m_now)
            r.recallReadyAt = static_cast<i64>(std::time(nullptr)) + static_cast<i64>(std::ceil(it->second - m_now));
    r.explored = p.map.explored.cellsBlob();
    r.townsVisited = p.map.explored.townsText();
    for (const auto& [skill, xp] : p.skills.set.all()) r.skills.emplace_back(skill, xp);
    r.recipes.assign(p.recipes.learned.begin(), p.recipes.learned.end());
    r.reputation.assign(p.reputation.standing.begin(), p.reputation.standing.end());
    r.friends = p.friends;
    r.ignores = p.ignores;
    const i64 day = static_cast<i64>(std::time(nullptr)) / 86400; // Stage 15: only today's lockouts matter
    for (const auto& [dungeon, d] : p.heroicDays)
        if (d >= day) r.heroicLockouts.emplace_back(dungeon, d);
    for (const auto& [id, a] : p.achievements)
        if (a.progress > 0 || a.completed > 0) r.achievements.push_back({id, a.progress, a.completed});
    r.title = p.title;
    for (int i = 0; i < p.bank.slots(); ++i)
        if (!std::holds_alternative<std::monostate>(p.bank.at(kBankBase + i))) r.inventory.emplace_back(kBankBase + i, p.bank.at(kBankBase + i));
    return r;
}

// ---- bind points (Stage 10; docs/WORLD_MAP_AND_TRAVEL.md#bind-points) ---------------------------

std::string GameServer::townNameAt(const glm::vec3& pos) const
{
    const auto& towns = m_generator->placer().towns();
    if (!towns.enabled()) return {};
    const i32 x = floorToInt(pos.x), z = floorToInt(pos.z);
    for (const auto& plan : towns.plansTouching(x, z, x, z))
        if (plan && plan->ok() && x >= plan->site.minX() && x <= plan->site.maxX() && z >= plan->site.minZ() && z <= plan->site.maxZ())
            return plan->site.name;
    return {};
}

net::ActionResult GameServer::runBind(Player& p, const net::PlayerAction& a)
{
    const auto id = static_cast<net::NetId>(a.intAt(0));
    const entt::entity e = entityOf(id);
    const Combatant* c = e != entt::null && m_reg.valid(e) ? m_reg.try_get<Combatant>(e) : nullptr;
    const Creature* cr = c ? m_reg.try_get<Creature>(e) : nullptr;
    if (!cr || !cr->def || !cr->def->binds) return fail(a, "They can't bind you here");
    if (c->realm != p.realm || p.realm != kOverworld || glm::length(c->position - p.sim.state.position) > kBindRange) return fail(a, "Too far away");
    if (const Combatant* me = combatantOf(p.id); me && !me->alive()) return fail(a, "You're dead");
    std::string name = townNameAt(c->position);
    if (name.empty()) name = cr->def->name;
    // Where you stand now (next to them, on a floor): respawns land on it.
    p.bind = {true, p.sim.state.position, name};
    p.map.bindDirty = true; // the world map shows it
    saveCharacter(p, true);
    m_events.emit(GameEvent::OnPlayerBound, {{"player", static_cast<double>(p.id)}, {"npc", cr->def->id}, {"place", name}});
    BQ_LOG_INFO("server", "{} bound at {} ({:.1f}, {:.1f}, {:.1f})", p.name, name, p.bind.pos.x, p.bind.pos.y, p.bind.pos.z);
    return done(a, "You will return to " + name + " when you die");
}

// Stage 11 (docs/FACTIONS.md#priests): full health and mana, harmful statuses gone, free, once
// per cooldown. Nothing to mend uses no cooldown. The dialog stays open with the new wait.
net::ActionResult GameServer::runPriestHeal(Player& p, const net::PlayerAction& a)
{
    const auto id = static_cast<net::NetId>(a.intAt(0));
    const entt::entity e = entityOf(id);
    const Combatant* c = e != entt::null && m_reg.valid(e) ? m_reg.try_get<Combatant>(e) : nullptr;
    const Creature* cr = c ? m_reg.try_get<Creature>(e) : nullptr;
    if (!cr || !cr->def || !cr->def->heals) return fail(a, "They can't heal you");
    if (c->realm != p.realm || glm::length(c->position - p.sim.state.position) > kBindRange) return fail(a, "Too far away");
    Combatant* me = combatantOf(p.id);
    if (!me || !me->alive()) return fail(a, "You're dead");
    if (m_now < p.priestReadyAt)
        return fail(a, std::format("{} can heal you again in {} s", cr->def->name, static_cast<int>(std::ceil(p.priestReadyAt - m_now))));
    const bool hurt = me->vitals.health < me->vitals.maxHealth || me->vitals.mana < me->vitals.maxMana;
    const bool ailing = std::any_of(me->statuses.active().begin(), me->statuses.active().end(), [](const ActiveStatus& s)
    { return s.def && s.def->harmful; });
    if (!hurt && !ailing) return fail(a, "You're in good health");
    me->vitals.health = me->vitals.maxHealth;
    me->vitals.mana = me->vitals.maxMana;
    const size_t cured = purgeStatuses(*me, true, "cured");
    p.priestReadyAt = m_now + m_content.config.priests.cooldownSeconds;
    m_events.emit(GameEvent::OnNpcInteracted, {{"player", static_cast<double>(p.id)}, {"npc", cr->def->id}});
    // The dialog shows the new wait.
    if (p.quests.offer.open && p.quests.offer.entity == id)
    {
        const auto vit = m_vendors.find(id);
        const VendorDef* vendor = vit != m_vendors.end() ? m_content.items.vendor(vit->second.vendor) : nullptr;
        sendQuestOffer(p, vendor ? vendor->name : cr->def->name, vendor != nullptr, cr->def->binds, cr->def->caravan, true, cr->def->artificer);
    }
    return done(a, cured ? std::format("{} heals you and lifts {} ailment{}", cr->def->name, cured, cured == 1 ? "" : "s") : cr->def->name + " heals you");
}

// Stage 11 (docs/ITEMS_AND_CRAFTING.md#rolled-gear): an Artificer takes one voucher and makes a
// piece of gear for the slot and focuses the player picked, at the player's level. Stage 14: with
// a set (int 4, an index into the sets; -1 none), it takes the set's seal in place of the voucher
// and the piece carries the set's affix.
net::ActionResult GameServer::runCommission(Player& p, const net::PlayerAction& a)
{
    const auto id = static_cast<net::NetId>(a.intAt(0));
    const entt::entity e = entityOf(id);
    const Combatant* c = e != entt::null && m_reg.valid(e) ? m_reg.try_get<Combatant>(e) : nullptr;
    const Creature* cr = c ? m_reg.try_get<Creature>(e) : nullptr;
    if (!cr || !cr->def || !cr->def->artificer) return fail(a, "They don't make gear");
    if (c->realm != p.realm || glm::length(c->position - p.sim.state.position) > kBindRange) return fail(a, "Too far away");
    GearRoll roll;
    roll.slot = static_cast<EquipSlot>(a.intAt(1));
    if (std::find(kRollSlots.begin(), kRollSlots.end(), roll.slot) == kRollSlots.end() || a.intAt(1) < 0) return fail(a, "Pick what to make");
    for (int i : {2, 3})
    {
        const i32 f = a.intAt(i, -1);
        if (f < 0) continue;
        if (f >= static_cast<i32>(kGearFocusCount)) return fail(a, "Pick one or two focuses");
        roll.focus.push_back(static_cast<GearFocus>(f));
    }
    if (roll.focus.empty()) return fail(a, "Pick one or two focuses");
    if (roll.focus.size() == 2 && roll.focus[0] == roll.focus[1]) roll.focus.pop_back();
    const ItemDatabase& db = m_content.items;
    std::string voucher = m_content.config.artificer.voucher;
    if (const i32 si = a.intAt(4, -1); si >= 0)
    {
        if (si >= static_cast<i32>(db.sets().size())) return fail(a, "Unknown set");
        const SetDef& s = db.sets()[static_cast<size_t>(si)];
        if (p.level < s.level) return fail(a, std::format("The {} set needs level {}", s.name, s.level));
        roll.set = s.id;
        voucher = s.seal;
    }
    if (p.inv.count(voucher) == 0) return fail(a, "You need " + db.displayName(voucher));
    roll.level = p.level;
    roll.seed = (static_cast<u64>(rollCount(0, 0xFFFFFFFEu)) << 32) | rollCount(0, 0xFFFFFFFEu); // (rollCount spans max - min + 1)
    std::string why;
    auto made = rollGear(db, roll, &why);
    if (!made) return fail(a, why);
    Inventory bag = p.inv;
    if (!bag.take(voucher, {}, 1)) return fail(a, "You need " + db.displayName(voucher));
    made->uid = m_nextGearUid;
    const std::string name = gearName(*made, db);
    if (!bag.addGear(std::move(*made))) return fail(a, "Make room in your bag first");
    ++m_nextGearUid;
    p.inv = std::move(bag);
    saveCharacter(p, true);
    m_events.emit(GameEvent::OnNpcInteracted, {{"player", static_cast<double>(p.id)}, {"npc", cr->def->id}});
    BQ_LOG_INFO("server", "{} commissioned {} from {}", p.name, name, cr->def->name);
    return done(a, cr->def->name + " makes you " + name);
}

void GameServer::saveCharacter(Player& p, bool now)
{
    p.saveDirty = true;
    if (now) flushCharacters(false);
}

void GameServer::flushCharacters(bool all)
{
    std::vector<persist::store::SaveRow> rows;
    for (auto& [_, p] : m_players)
    {
        if (p.account.empty() || (!all && !p.saveDirty && !p.inventorySaveDirty)) continue;
        persist::store::SaveRow row{p.account, recordOf(p), p.inventorySaveDirty};
        m_characters[p.account] = row.character;
        p.saveDirty = p.inventorySaveDirty = false;
        if (m_io) rows.push_back(std::move(row));
    }
    m_lastFlush = m_now;
    std::vector<persist::MailOp> mail = std::move(m_mailOps); // Stage 12: in the same transaction
    m_mailOps.clear();
    std::vector<persist::CompanyOp> companies = std::move(m_companyOps); // and company changes
    m_companyOps.clear();
    std::vector<persist::ShelfRecord> shelves; // and pawn shop shelves (Stage 13), on unix time
    if (!m_shelvesDirty.empty())
    {
        const i64 unix = unixSeconds();
        for (const auto& [_, v] : m_vendors)
        {
            if (v.place.empty() || !m_shelvesDirty.contains(v.place)) continue;
            persist::ShelfRecord s{v.place, {}};
            for (const auto& r : v.resold)
                s.items.push_back({r.item, r.price, unix + std::llround(r.from - m_now), unix + std::llround(r.until - m_now)});
            shelves.push_back(std::move(s));
        }
        m_shelvesDirty.clear();
    }
    persist::MarketChanges market = std::move(m_marketOps); // and the market (Stage 13)
    m_marketOps = {};
    std::vector<persist::AuditRow> audit = std::move(m_auditOps); // Stage 16: what the audit log says of it
    m_auditOps.clear();
    if (!m_io) return;
    const u64 uid = m_nextGearUid;
    if (rows.empty() && mail.empty() && companies.empty() && shelves.empty() && market.empty() && audit.empty() && uid == m_gearUidSaved) return;
    m_gearUidSaved = uid;
    m_io->post([rows = std::move(rows), mail = std::move(mail), companies = std::move(companies), shelves = std::move(shelves), market = std::move(market),
                   audit = std::move(audit), uid](persist::Database& db)
    {
        if (!persist::store::saveCharacters(db, rows, mail, companies, shelves, market))
            BQ_LOG_ERROR("db", "saving {} character(s), {} mail, {} company change(s) and {} shel{} failed", rows.size(), mail.size(), companies.size(),
                shelves.size(), shelves.size() == 1 ? "f" : "ves");
        if (!persist::store::appendAudit(db, audit)) BQ_LOG_ERROR("db", "writing {} audit row(s) failed", audit.size());
        persist::store::setMeta(db, "next_gear_uid", std::to_string(uid));
    });
}

void GameServer::flushPersistence()
{
    flushCharacters(true);
    flushWorld();
    saveCreatureTimers();
    if (m_io) m_io->flush();
}

// ---- class, level, abilities ------------------------------------------------------------------

void GameServer::recomputeKnown(Player& p)
{
    const CombatDatabase& cdb = m_content.combat;
    p.known.clear();
    for (const char* id : kBasics)
        if (const AbilityDef* a = cdb.ability(id)) p.known.push_back(a);
    if (!p.cls.empty())
        for (const AbilityDef* a : cdb.knownAbilities(p.cls, p.spec, p.level))
            if (std::find(p.known.begin(), p.known.end(), a) == p.known.end()) p.known.push_back(a);
    for (const AbilityDef* a : cdb.talentGrants(p.talents)) // Stage 14: talents that grant an ability
        if (std::find(p.known.begin(), p.known.end(), a) == p.known.end()) p.known.push_back(a);
    p.talentMods.clear();
    p.keystones.clear();
    for (const auto& [id, rank] : p.talents)
        if (const auto t = cdb.talent(id); t.talent && !t.talent->script.empty() && rank > 0) p.keystones.emplace_back(t.talent, rank);
    for (const auto& [id, _] : p.talents)
        if (const auto t = cdb.talent(id); t.talent && !t.talent->ability.empty())
            if (const AbilityDef* a = cdb.ability(t.talent->ability)) p.talentMods[a] = cdb.talentMod(p.talents, a->id);
    p.characterSent = false;
}

std::string GameServer::tier2Of(const Player& p) const
{
    const auto line = m_content.combat.lineage(p.cls, p.spec);
    return line.empty() ? std::string() : line.front()->id;
}

bool GameServer::respecNear(const Player& p) const
{
    if (!p.respecNpc) return false;
    const entt::entity e = entityOf(p.respecNpc);
    if (e == entt::null || !m_reg.valid(e)) return false;
    const Combatant* c = m_reg.try_get<Combatant>(e);
    return c && c->alive() && c->realm == p.realm && glm::length(c->position - p.sim.state.position) <= 8.0f;
}

int GameServer::respecsInWindow(const Player& p) const
{
    const i64 window = m_content.config.classes.respecWindow;
    if (window <= 0 || p.respecs <= 0) return 0;
    return static_cast<i64>(std::time(nullptr)) - p.respecSince >= window ? 0 : p.respecs;
}

AbilityTalentMod GameServer::talentModOf(net::NetId caster, const AbilityDef& a) const
{
    const Player* p = const_cast<GameServer*>(this)->playerByEntity(caster);
    if (!p) return {};
    const auto it = p->talentMods.find(&a);
    return it == p->talentMods.end() ? AbilityTalentMod{} : it->second;
}

void GameServer::dropUnknownBarAbilities(Player& p)
{
    for (auto& s : p.bar) // abilities the character no longer has leave the bar
        if (s.kind == BarKind::Ability && std::find_if(p.known.begin(), p.known.end(), [&](const AbilityDef* k)
        { return k->id == s.id; }) == p.known.end())
            s = {}, p.barSent = false;
}

void GameServer::keystoneStats(Player& p, StatMap& stats)
{
    if (!m_scripts || p.keystones.empty()) return;
    for (const auto& [t, rank] : p.keystones)
    {
        const script::ScriptTable ctx{{"player", static_cast<double>(p.id)}, {"talent", t->id}, {"rank", static_cast<double>(rank)}};
        m_scripts->callHook(t->script, "modifyStats", ctx, stats);
    }
    clampPlayerStats(stats);
}

StatMap GameServer::baseStatsFor(const Player& p) const
{
    StatMap s = m_content.config.playerStats;
    if (!p.cls.empty())
        for (const auto& [k, v] : m_content.combat.classStats(p.cls, p.spec, p.level)) s[k] += v;
    for (const auto& [k, v] : m_content.combat.talentStats(p.talents)) s[k] += v; // Stage 14
    return s;
}

void GameServer::setLevel(Player& p, int level)
{
    const auto& prog = m_content.combat.progression();
    level = std::clamp(level, 1, prog.levelCap);
    const int before = p.level;
    p.level = level;
    if (level != before) p.xp = 0;
    if (level < before && !p.talents.empty()) p.talents = m_content.combat.validTalents(tier2Of(p), p.talents, level);
    recomputeKnown(p);
    if (addAbilitiesToBar(p.bar, barAbilities(p.known, p.inv, m_content.items)) > 0) p.barSent = false;
    p.statsDirty = true;
    if (Combatant* c = combatantOf(p.id)) c->level = level;
    for (int l = before + 1; l <= level; ++l)
        m_events.emit(GameEvent::OnClassLevelUp, {{"player", static_cast<double>(p.id)}, {"class", p.spec.empty() ? p.cls : p.spec}, {"level", static_cast<double>(l)}});
    saveCharacter(p, level != before); // a level up is written right away
}

void GameServer::grantXp(Player& p, u32 xp)
{
    const auto& prog = m_content.combat.progression();
    if (p.cls.empty() || p.level >= prog.levelCap || xp == 0) return;
    p.xp += xp;
    int level = p.level;
    u32 left = p.xp;
    while (level < prog.levelCap && left >= prog.xpFor(level))
    {
        left -= prog.xpFor(level);
        ++level;
    }
    if (level != p.level)
    {
        setLevel(p, level);
        p.xp = level >= prog.levelCap ? 0 : left;
        message(p, "Level " + std::to_string(level) + "!");
        if (const int tier = m_content.combat.nextChoiceTier(p.cls, p.spec, level); tier && m_content.combat.nextChoiceTier(p.cls, p.spec, p.level - 1) != tier)
            message(p, tier == 2 ? "You can choose your path (Character window, P)." : "You can choose a specialization (Character window, P).");
        if (Combatant* c = combatantOf(p.id)) c->vitals.health = c->vitals.maxHealth; // a level-up heals
    }
    p.characterSent = false;
    saveCharacter(p);
}

void GameServer::sendCharacterState(Player& p)
{
    p.characterSent = true;
    const auto& prog = m_content.combat.progression();
    net::CharacterState s;
    s.cls = p.cls.empty() ? 0 : ItemDatabase::hashId(p.cls);
    s.spec = p.spec.empty() ? 0 : ItemDatabase::hashId(p.spec);
    s.level = static_cast<u8>(std::clamp(p.level, 1, 255));
    s.xp = p.xp;
    s.xpToNext = prog.xpFor(p.level);
    if (p.cls.empty()) s.flags |= net::kCharNeedsClass;
    if (m_content.combat.nextChoiceTier(p.cls, p.spec, p.level)) s.flags |= net::kCharCanSpecialize;
    if (m_cfg.devCommands) s.flags |= net::kCharDevCommands;
    if (m_noAggro) s.flags |= net::kCharNoAggro;
    if (const Role role = roleOf(holderOf(p.account)); role >= Role::Mod) s.flags |= role >= Role::Admin ? net::kCharMod | net::kCharAdmin : net::kCharMod;
    if (m_cfg.devCommands || (p.respecNpc && respecNear(p))) s.flags |= net::kCharCanRespec;
    for (const auto& [id, rank] : p.talents) s.talents.push_back({ItemDatabase::hashId(id), static_cast<u8>(std::clamp(rank, 1, 255))});
    s.respecs = static_cast<u8>(respecsInWindow(p));
    for (const AbilityDef* a : p.known) s.abilities.push_back(ItemDatabase::hashId(a->id));
    for (const auto& [a, until] : p.cooldownUntil)
        if (until > m_now) s.cooldowns.push_back({ItemDatabase::hashId(a->id), static_cast<f32>(until - m_now), static_cast<f32>(a->cooldown)});
    for (const auto& [group, cd] : p.itemCooldownUntil) // Stage 9: consumable cooldown groups
        if (cd.until > m_now)
            s.cooldowns.push_back({itemCooldownHash(group), static_cast<f32>(cd.until - m_now), static_cast<f32>(cd.total)});
    s.globalCooldown = static_cast<f32>(std::max(0.0, p.gcdUntil - m_now));
    s.gold = p.gold;
    m_host.send(p.clientId, net::Channel::Control, net::encode(s), true);
}

net::ActionResult GameServer::runCharacterAction(Player& p, const net::PlayerAction& a)
{
    const CombatDatabase& cdb = m_content.combat;
    switch (a.kind)
    {
        case net::ActionKind::ChooseClass:
        {
            const ClassDef* c = cdb.cls(a.strAt(0));
            if (!c || c->tier != 1) return fail(a, "Unknown class");
            if (!p.cls.empty() && !m_cfg.devCommands) return fail(a, "You already have a class");
            giveClass(p, *c);
            saveCharacter(p);
            return done(a, "You are now a " + c->name);
        }
        case net::ActionKind::ChooseSpec:
        {
            // Tier 2 (a Path, House, Guild or School) under the class, or tier 3 under the chosen tier 2.
            const ClassDef* s = cdb.cls(a.strAt(0));
            const auto line = cdb.lineage(p.cls, p.spec);
            if (!s || p.cls.empty() || !((s->tier == 2 && s->parent == p.cls) || (s->tier == 3 && !line.empty() && s->parent == line.front()->id)))
                return fail(a, s && s->tier == 3 ? "Choose its path first" : "That isn't a specialization of your class");
            if (p.level < s->unlockLevel) return fail(a, "Reach level " + std::to_string(s->unlockLevel) + " first");
            if (!m_cfg.devCommands && ((s->tier == 2 && !line.empty()) || (s->tier == 3 && line.size() > 1)))
                return fail(a, s->tier == 2 ? "You already chose your path" : "You already chose a specialization");
            if (s->tier == 2 && tier2Of(p) != s->id) p.talents.clear(); // talents belong to a tier 2's tree
            p.spec = s->id;
            setLevel(p, p.level);
            dropUnknownBarAbilities(p); // a Dev change of path takes the old one's abilities away
            saveCharacter(p);
            return done(a, (s->tier == 2 ? "You follow the " : "Specialized as ") + s->name);
        }
        case net::ActionKind::TalentLearn: // Stage 14 milestone 2
        {
            const std::string id = a.strAt(0);
            if (const std::string why = cdb.talentBlocker(tier2Of(p), p.talents, p.level, id); !why.empty()) return fail(a, why);
            const auto t = cdb.talent(id);
            const int rank = ++p.talents[id];
            recomputeKnown(p);
            if (addAbilitiesToBar(p.bar, barAbilities(p.known, p.inv, m_content.items)) > 0) p.barSent = false;
            p.statsDirty = true;
            saveCharacter(p);
            return done(a, t.talent->ranks > 1 ? std::format("{} (rank {} of {})", t.talent->name, rank, t.talent->ranks) : t.talent->name);
        }
        case net::ActionKind::TalentReset:
        {
            const int what = a.intAt(0, 0);
            if (what < 0 || what > 2) return fail(a, "Unknown reset");
            if (!m_cfg.devCommands && !respecNear(p)) return fail(a, "Ask a Guildmaster to reset your training");
            const auto line = cdb.lineage(p.cls, p.spec);
            if (what == 0 && p.talents.empty()) return fail(a, "You have no talents to reset");
            if (what == 1 && line.size() < 2) return fail(a, "You haven't chosen a specialization");
            if (what == 2 && line.empty()) return fail(a, "You haven't chosen a path");
            const int inWindow = respecsInWindow(p);
            const u64 cost = m_content.config.classes.respecCost(what, p.level, inWindow);
            if (a.intAt(1, -1) >= 0 && static_cast<u64>(a.intAt(1, -1)) != cost) return fail(a, std::format("It costs {} gold now", cost));
            if (p.gold < cost) return fail(a, std::format("It costs {} gold", cost));
            if (cost > 0) takeGold(p, cost, "respec");
            if (inWindow == 0) p.respecs = 0, p.respecSince = static_cast<i64>(std::time(nullptr));
            ++p.respecs;
            p.talents.clear();
            if (what == 1) p.spec = line.front()->id;
            if (what == 2) p.spec.clear();
            setLevel(p, p.level); // abilities, stats and the save
            dropUnknownBarAbilities(p);
            static constexpr const char* kWhat[] = {"Your talents are reset", "Your talents and specialization are reset", "Your path, specialization and talents are reset"};
            return done(a, cost > 0 ? std::format("{} for {} gold", kWhat[what], cost) : std::string(kWhat[what]));
        }
        case net::ActionKind::SetLook:
        {
            if (m_content.appearance.empty()) return fail(a, "Appearance catalog unavailable");
            if (a.ints.size() < 15) return fail(a, "Incomplete appearance data");
            model::CharacterLook l;
            l.species = static_cast<u32>(a.ints[0]);
            l.skinColor = static_cast<u32>(a.ints[1]);
            l.hairColor = static_cast<u32>(a.ints[2]);
            l.eyeColor = static_cast<u32>(a.ints[3]);
            l.accentColor = static_cast<u32>(a.ints[4]);
            l.baseSkin = static_cast<u32>(a.ints[5]);
            l.complexion = static_cast<u32>(a.ints[6]);
            l.marking = static_cast<u32>(a.ints[7]);
            l.eyes = static_cast<u32>(a.ints[8]);
            l.brows = static_cast<u32>(a.ints[9]);
            l.mouth = static_cast<u32>(a.ints[10]);
            l.facialHair = static_cast<u32>(a.ints[11]);
            l.hair = static_cast<u32>(a.ints[12]);
            l.accessory = static_cast<u32>(a.ints[13]);
            l.accessory2 = static_cast<u32>(a.ints[14]);
            if (a.ints.size() >= 27)
            {
                l.bodyType = static_cast<u32>(a.ints[15]);
                l.primaryColor = static_cast<u32>(a.ints[16]);
                l.secondaryColor = static_cast<u32>(a.ints[17]);
                l.headgear = static_cast<u32>(a.ints[18]);
                l.top = static_cast<u32>(a.ints[19]);
                l.hands = static_cast<u32>(a.ints[20]);
                l.waist = static_cast<u32>(a.ints[21]);
                l.legs = static_cast<u32>(a.ints[22]);
                l.feet = static_cast<u32>(a.ints[23]);
                l.back = static_cast<u32>(a.ints[24]);
                l.mainHand = static_cast<u32>(a.ints[25]);
                l.offHand = static_cast<u32>(a.ints[26]);
            }
            p.look = m_content.appearance.sanitize(l);
            p.statsDirty = true; // broadcasts updated EntityAppearance to self & nearby clients
            saveCharacter(p);
            return done(a, "Appearance updated");
        }
        case net::ActionKind::SetLevel:
        {
            if (!m_cfg.devCommands) return fail(a, "Dev commands are off on this server");
            if (p.cls.empty()) return fail(a, "Choose a class first");
            setLevel(p, a.intAt(0, p.level));
            if (Combatant* c = combatantOf(p.id)) c->vitals.health = c->vitals.maxHealth;
            return done(a, "Level " + std::to_string(p.level));
        }
        case net::ActionKind::SetNoAggro:
        {
            if (!m_cfg.devCommands) return fail(a, "Dev commands are off on this server");
            const bool next = a.ints.empty() ? !m_noAggro : (a.intAt(0) != 0);
            setNoAggro(next);
            return done(a, next ? "Mobs now ignore players" : "Mobs now aggro players");
        }
        case net::ActionKind::SetSkill: // Stage 10 (docs/SKILLS.md)
        {
            if (!m_cfg.devCommands) return fail(a, "Dev commands are off on this server");
            const SkillDatabase& sdb = m_content.skills;
            const std::string id = a.strAt(0);
            if (!id.empty() && !sdb.find(id)) return fail(a, "unknown skill");
            const int level = std::clamp(a.intAt(0, 1), 1, sdb.maxLevel());
            for (const auto& s : sdb.skills())
            {
                if (!id.empty() && s.id != id) continue;
                p.skills.set.set(s.id, sdb.xpForLevel(level));
                if (std::find(p.skills.changed.begin(), p.skills.changed.end(), s.id) == p.skills.changed.end()) p.skills.changed.push_back(s.id);
            }
            p.saveDirty = true;
            return done(a, (id.empty() ? std::string("Every skill") : sdb.find(id)->name) + " at level " + std::to_string(level));
        }
        case net::ActionKind::DevGold: // Stage 12 play test
        {
            if (!m_cfg.devCommands) return fail(a, "Dev commands are off on this server");
            const i32 amount = a.intAt(0, 0);
            if (amount <= 0 || amount > 1000000) return fail(a, "1 to 1,000,000 gold");
            giveGold(p, static_cast<u64>(amount), "dev");
            return done(a, std::format("+{} gold", amount));
        }
        case net::ActionKind::DevMarketTick: // Stage 13 milestone 10: /market tick
        {
            if (!m_cfg.devCommands) return fail(a, "Dev commands are off on this server");
            if (m_content.npcMarket.basket.empty()) return fail(a, "The NPC market has no basket");
            const NpcMarketRun r = runNpcMarket();
            return done(a, std::format("Market tick: {} posted {} lot{}, bought {} for {} gold ({} of {} gold spent today)", m_content.config.market.npc.seller, r.posted, r.posted == 1 ? "" : "s", r.bought, r.gold, m_npcDay.gold, m_content.config.market.npc.dailyGold));
        }
        case net::ActionKind::DevEconomy: // Stage 13 milestone 11: /economy
        {
            if (!m_cfg.devCommands) return fail(a, "Dev commands are off on this server");
            const auto lines = economySummary();
            for (size_t i = 1; i < lines.size(); ++i) systemChat(p, lines[i]);
            return done(a, lines.front());
        }
        case net::ActionKind::SetReputation: // Stage 11 (docs/FACTIONS.md#reputation)
        {
            if (!m_cfg.devCommands) return fail(a, "Dev commands are off on this server");
            const FactionDatabase& fdb = m_content.factions;
            const std::string id = a.strAt(0);
            if (!id.empty() && (!fdb.find(id) || !fdb.find(id)->reputation)) return fail(a, "unknown faction");
            const i32 to = fdb.clampStanding(a.intAt(0, 0));
            for (const FactionDef* f : fdb.tracked())
                if (id.empty() || f->id == id) changeStanding(p, f->id, to - standing(p, f->id), false);
            return done(a, std::format("{} at {} ({})", id.empty() ? std::string("Every faction") : fdb.find(id)->name, to, fdb.tierAt(to).name));
        }
        case net::ActionKind::ResetClass:
        {
            if (!m_cfg.devCommands) return fail(a, "Dev commands are off on this server");
            p.cls.clear();
            p.spec.clear();
            p.talents.clear();
            p.level = std::max(1, m_cfg.startLevel);
            p.xp = 0;
            recomputeKnown(p);
            dropUnknownBarAbilities(p); // abilities of the old class leave the bar
            p.barSent = false;
            p.statsDirty = true;
            if (Combatant* c = combatantOf(p.id)) c->level = p.level;
            saveCharacter(p);
            return done(a, "Class reset");
        }
        default: break;
    }
    return fail(a, "unknown action");
}

// A starter class: from the in-world picker (Dev servers change it) or, on the first entry, the
// create screen's choice (Stage 16 milestone 4).
void GameServer::giveClass(Player& p, const ClassDef& c)
{
    const bool fresh = p.cls.empty();
    p.cls = c.id;
    p.spec.clear();
    p.talents.clear();
    if (!fresh) p.level = std::max(1, m_cfg.startLevel), p.xp = 0;
    setLevel(p, p.level);
    // A first class: its abilities go to the front of the bar.
    if (fresh)
    {
        ActionBar bar = defaultActionBar(p.inv, m_content.items, barAbilities(p.known, p.inv, m_content.items));
        // Keep anything the player already put on the bar that the default doesn't have.
        for (const auto& s : p.bar)
            if (s.kind != BarKind::Empty && std::find(bar.begin(), bar.end(), s) == bar.end())
            {
                auto free = std::find_if(bar.begin(), bar.end(), [](const BarSlot& b)
                {
                    return b.kind == BarKind::Empty;
                });
                if (free != bar.end()) *free = s;
            }
        p.bar = bar;
        p.barSent = false;
    }
}

void GameServer::saveStartChoices()
{
    nlohmann::json j = nlohmann::json::object();
    for (const auto& [key, c] : m_startChoices)
        j[key] = {{"class", c.cls}, {"look", c.look && !m_content.appearance.empty() ? m_content.appearance.serializeLookJson(*c.look) : std::string()}};
    if (m_io)
        m_io->post([text = j.dump()](persist::Database& db)
        { persist::store::setMeta(db, "start_choices", text); });
}

// The create screen's class and look, on the character's first entry.
void GameServer::applyStartChoice(Player& p)
{
    const auto it = m_startChoices.find(p.account);
    if (it == m_startChoices.end()) return;
    const StartChoice c = std::move(it->second);
    m_startChoices.erase(it);
    saveStartChoices();
    if (c.look) p.look = c.look; // over the look a new character gets from its name
    if (const ClassDef* cls = m_content.combat.cls(c.cls); cls && cls->tier == 1 && p.cls.empty()) giveClass(p, *cls);
    p.statsDirty = true;
}

} // namespace bq::sim
