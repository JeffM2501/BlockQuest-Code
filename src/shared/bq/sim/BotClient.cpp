#include "bq/sim/BotClient.h"

#include "bq/sim/NodeIndex.h"

#include "bq/schema/Chunk.h"
#include "bq/sim/PlayerSim.h"

#include <glm/geometric.hpp>

#include "bq/core/Sha256.h"

#include <algorithm>
#include <cmath>

namespace bq::sim
{

std::array<u8, net::kAccountKeySize> botAccountKey(std::string_view name)
{
    const std::string seed = "blockquest-bot:" + std::string(name);
    return sha256({reinterpret_cast<const u8*>(seed.data()), seed.size()});
}

BotClient::BotClient(BotConfig cfg) : m_cfg(std::move(cfg)), m_rng(m_cfg.seed) {}

bool BotClient::start()
{
    net::ClientHello hello;
    hello.contentHash = m_cfg.contentHash;
    hello.playerName = m_cfg.name;
    hello.streamRadius = m_cfg.streamRadius;
    hello.hasDebugSpawn = true;
    hello.debugSpawnX = m_cfg.spawn.x;
    hello.debugSpawnZ = m_cfg.spawn.y;
    hello.accountKey = m_cfg.accountKey ? *m_cfg.accountKey : botAccountKey(m_cfg.name);
    hello.sessionToken = m_cfg.sessionToken; // Stage 16: for --auth master servers
    // Stage 16 milestone 3: in a server's character lobby, play (or make) the character named
    // like the bot.
    m_conn.setAutoCharacter(m_cfg.name);
    m_startedAt = Clock::now();
    return m_conn.connect(m_cfg.host, m_cfg.port, hello);
}

void BotClient::sendChat(net::ChatChannel ch, const std::string& text, const std::string& target)
{
    m_conn.send(net::Channel::Control, net::encode(net::ChatSend{ch, target, text}), true);
}

void BotClient::stop()
{
    m_finalWireSent = m_conn.wireBytesSent();
    m_finalWireReceived = m_conn.wireBytesReceived();
    m_finalDgSent = m_conn.datagramsSent();
    m_finalDgReceived = m_conn.datagramsReceived();
    if (m_conn.state() == net::ConnectionState::Connected) m_conn.disconnect(net::DisconnectReason::ClientQuit, 500);
}

BotStats BotClient::stats() const
{
    BotStats s = m_stats;
    const bool live = m_conn.state() == net::ConnectionState::Connected;
    s.wireSent = live ? m_conn.wireBytesSent() : m_finalWireSent;
    s.wireReceived = live ? m_conn.wireBytesReceived() : m_finalWireReceived;
    s.datagramsSent = live ? m_conn.datagramsSent() : m_finalDgSent;
    s.datagramsReceived = live ? m_conn.datagramsReceived() : m_finalDgReceived;
    return s;
}

void BotClient::enterRealm(const net::RealmChange& rc)
{
    m_realm = rc.realm;
    m_dungeonId = rc.dungeonId;
    m_known.clear();
    m_kinds.clear();
    m_entityPos.clear();
    m_entityState.clear();
    m_statuses.clear();
    for (auto it = m_appearances.begin(); it != m_appearances.end();) it = it->first == m_entityId ? std::next(it) : m_appearances.erase(it);
    m_encounter.reset();
    m_portalGroup.reset();
    m_position = rc.spawn;
    m_havePosition = true;
    m_waypoint = {rc.spawn.x, rc.spawn.z};
    m_progressFrom = m_position;
}

std::vector<net::NetId> BotClient::knownCreatures() const
{
    std::vector<net::NetId> out;
    for (const auto& [id, k] : m_kinds)
        if (k.first == net::EntityKind::Creature && m_known.contains(id)) out.push_back(id);
    std::sort(out.begin(), out.end());
    return out;
}

std::optional<glm::vec3> BotClient::positionOf(net::NetId id) const
{
    auto it = m_entityPos.find(id);
    if (it == m_entityPos.end()) return std::nullopt;
    return it->second;
}

void BotClient::handle(const net::Packet& p)
{
    auto type = net::peekType(p);
    if (!type) return;
    switch (*type)
    {
        case net::MessageType::PortalGroup:
            if (auto m = net::decodePortalGroup(p))
            {
                if (m->countdown < 0.0f) m_portalGroup.reset();
                else m_portalGroup = *m;
            }
            break;
        case net::MessageType::EncounterState:
            if (auto m = net::decodeEncounterState(p)) m_encounter = *m;
            break;
        case net::MessageType::CreatureYell:
            if (auto m = net::decodeCreatureYell(p)) m_yells.push_back(*m);
            break;
        case net::MessageType::ServerMessage:
            if (auto m = net::decodeServerMessage(p))
            {
                m_messages.push_back(m->text);
                m_banners += m->banner ? 1 : 0;
            }
            break;
        case net::MessageType::ChatMessage:
            if (auto m = net::decodeChatMessage(p))
            {
                m_chat.push_back(std::move(*m));
                if (m_chat.size() > 512) m_chat.erase(m_chat.begin());
            }
            break;
        case net::MessageType::PartyState:
            if (auto m = net::decodePartyState(p))
            {
                if (m->members.empty()) m_party.reset();
                else m_party = std::move(*m);
            }
            break;
        case net::MessageType::RaidState:
            if (auto m = net::decodeRaidState(p))
            {
                if (m->raidId == 0) m_raid.reset();
                else m_raid = std::move(*m);
            }
            break;
        case net::MessageType::ReadyCheckState:
            if (auto m = net::decodeReadyCheckState(p))
            {
                if (m->from.empty()) m_readyCheck.reset();
                else m_readyCheck = std::move(*m);
            }
            break;
        case net::MessageType::MarkerState:
            if (auto m = net::decodeMarkerState(p)) m_markers = std::move(m->marks);
            break;
        case net::MessageType::GroupLootState:
            if (auto m = net::decodeGroupLootState(p))
            {
                m_groupLoot = std::move(m->boxes);
                ++m_groupLootUpdates;
            }
            break;
        case net::MessageType::PartyInvite:
            if (auto m = net::decodePartyInvite(p)) m_partyInvite = *m;
            break;
        case net::MessageType::TradeState:
            if (auto m = net::decodeTradeState(p)) m_trade = std::move(*m);
            break;
        case net::MessageType::MapState:
            if (auto m = net::decodeMapState(p)) m_map.apply(*m);
            break;
        case net::MessageType::SkillState:
            if (auto m = net::decodeSkillState(p))
            {
                if (m->full) m_skills.clear();
                for (const auto& s : m->skills) m_skills.set(s.skill, s.xp);
                m_haveSkills = true;
            }
            break;
        case net::MessageType::RecipeState:
            if (auto m = net::decodeRecipeState(p))
            {
                if (m->full) m_recipes.clear();
                m_recipes.insert(m->recipes.begin(), m->recipes.end());
            }
            break;
        case net::MessageType::CompanyState: // Stage 12
            if (auto m = net::decodeCompanyState(p))
            {
                m_company = std::move(*m);
                ++m_companyStates;
            }
            break;
        case net::MessageType::CompanyInvite:
            if (auto m = net::decodeCompanyInvite(p)) m_companyInvite = std::move(*m);
            break;
        case net::MessageType::CompanyVault: // milestone 10
            if (auto m = net::decodeCompanyVault(p)) m_vault = std::move(*m);
            break;
        case net::MessageType::MailState: // Stage 12
            if (auto m = net::decodeMailState(p))
            {
                m_mail = std::move(*m);
                ++m_mailStates;
            }
            break;
        case net::MessageType::WhoList: // Stage 12
            if (auto m = net::decodeWhoList(p))
            {
                m_who = std::move(*m);
                ++m_whoLists;
            }
            break;
        case net::MessageType::FriendsState: // Stage 12
            if (auto m = net::decodeFriendsState(p))
            {
                m_friends = std::move(*m);
                ++m_friendsStates;
            }
            break;
        case net::MessageType::RepState:
            if (auto m = net::decodeRepState(p))
            {
                if (m->full) m_reputation.clear();
                for (const auto& s : m->standings)
                    if (s.standing == 0) m_reputation.erase(s.faction);
                    else m_reputation[s.faction] = s.standing;
                m_haveReputation = true;
            }
            break;
        case net::MessageType::AchievementState: // Stage 15
            if (auto m = net::decodeAchievementState(p))
            {
                if (m->full) m_achievements.clear();
                for (auto& e : m->entries) m_achievements[e.id] = e;
                m_title = m->title;
                ++m_achievementStates;
            }
            break;
        case net::MessageType::CaravanState:
            if (auto m = net::decodeCaravanState(p))
            {
                if (m->master == 0) m_caravan.reset();
                else m_caravan = std::move(*m);
            }
            break;
        case net::MessageType::BankState:
            if (auto m = net::decodeBankState(p))
            {
                if (m->banker == 0) m_bank.reset();
                else m_bank = std::move(*m);
            }
            break;
        case net::MessageType::MarketState:
            if (auto m = net::decodeMarketState(p))
            {
                m_market = std::move(*m);
                ++m_marketStates;
            }
            break;
        case net::MessageType::BazaarState:
            if (auto m = net::decodeBazaarState(p)) m_bazaar = std::move(*m);
            break;
        case net::MessageType::StallShow:
            if (auto m = net::decodeStallShow(p)) m_stallShow = std::move(*m);
            break;
        case net::MessageType::ConsignState:
            if (auto m = net::decodeConsignState(p)) m_consign = std::move(*m);
            break;
        case net::MessageType::VendorStock:
            if (auto m = net::decodeVendorStock(p))
            {
                if (m->vendor == 0) m_vendor.reset();
                else m_vendor = std::move(*m);
            }
            break;
        case net::MessageType::DuelState:
            if (auto m = net::decodeDuelState(p)) m_duel = *m;
            break;
        case net::MessageType::WorldTime:
            if (auto m = net::decodeWorldTime(p)) m_worldTime = *m;
            break;
        case net::MessageType::QuestLogState:
            if (auto m = net::decodeQuestLogState(p)) m_questLog = std::move(*m);
            break;
        case net::MessageType::DialogueState:
            if (auto m = net::decodeDialogueState(p))
            {
                if (m->entity == 0) m_dialogue.reset();
                else m_dialogue = std::move(*m);
            }
            break;
        case net::MessageType::QuestOffer:
            if (auto m = net::decodeQuestOffer(p))
            {
                if (m->entries.empty() && !m->shop && !m->bind && !m->caravan && !m->heals && !m->artificer) m_questOffer.reset(); // an empty offer closes the dialog
                else m_questOffer = std::move(*m);
            }
            break;
        case net::MessageType::Snapshot:
            if (auto s = net::decodeSnapshot(p); s && !m_gate.staleSnapshot(s->serverTick))
            {
                if (m_havePosition) m_stats.distanceWalked += glm::length(s->selfPosition - m_position);
                m_position = s->selfPosition;
                m_havePosition = true;
                m_self = s->self;
                m_selfFlags = s->selfFlags;
                m_lastServerTick = s->serverTick;
                for (const auto& e : s->entities)
                {
                    m_entityPos[e.id] = e.position;
                    m_entityState[e.id] = e.state;
                    m_entityFlags[e.id] = e.flags;
                }
                ++m_stats.snapshots;
                m_stats.entityUpdates += s->entities.size();
            }
            break;
        case net::MessageType::EntitySpawn:
            if (auto s = net::decodeEntitySpawn(p))
            {
                m_known.insert(s->id);
                m_kinds[s->id] = {s->kind, s->archetype};
                m_entityPos[s->id] = s->position;
                m_entityState[s->id] = s->state;
                ++m_stats.spawns;
                m_stats.maxKnown = std::max(m_stats.maxKnown, m_known.size());
            }
            break;
        case net::MessageType::EntityDespawn:
            if (auto s = net::decodeEntityDespawn(p))
            {
                m_known.erase(s->id);
                m_entityFlags.erase(s->id);
                ++m_stats.despawns;
            }
            break;
        case net::MessageType::InventoryState:
        case net::MessageType::InventoryDelta:
            if (auto u = net::decodeInventoryUpdate(p))
            {
                if (u->full) m_inventory = Inventory{};
                for (auto& sl : u->slots) m_inventory.set(sl.ref, std::move(sl.content));
                m_inventory.takeDirty();
                m_haveInventory = true;
                ++m_stats.inventoryUpdates;
            }
            break;
        case net::MessageType::ActionResult:
            if (auto r = net::decodeActionResult(p))
            {
                ++m_stats.actionResults;
                if (!r->ok) ++m_stats.actionFailures;
                m_results[r->requestId] = *r;
            }
            break;
        case net::MessageType::PlayerStats:
            if (auto st = net::decodePlayerStats(p)) m_playerStats = st->stats;
            break;
        case net::MessageType::ActionBarState:
            if (auto b = net::decodeActionBarState(p)) m_actionBar = b->bar;
            break;
        case net::MessageType::CombatEvents:
            if (auto c = net::decodeCombatEvents(p))
            {
                for (const auto& e : c->events)
                {
                    if (e.source == m_entityId && e.target != m_entityId) ++m_stats.hitsDealt;
                    if (e.target == m_entityId && e.source != m_entityId) ++m_stats.hitsTaken;
                }
                if (!m_cfg.combat) m_combatEvents.insert(m_combatEvents.end(), c->events.begin(), c->events.end()); // load bots don't keep history
            }
            break;
        case net::MessageType::CastEvent:
            if (auto c = net::decodeCastEvent(p))
            {
                if (c->caster == m_entityId && c->phase == net::CastPhase::Rejected)
                {
                    ++m_stats.castsRejected;
                    if (c->seq == m_hideSeq) m_nextHide = m_hideUntil = 0.0, m_hideRetry = true; // try again soon
                }
                if (c->caster == m_entityId && c->phase == net::CastPhase::Complete && c->seq == m_hideSeq) ++m_stats.hides;
                if (!m_cfg.combat) m_castEvents.push_back(*c);
            }
            break;
        case net::MessageType::CharacterState:
            if (auto c = net::decodeCharacterState(p)) m_character = *c;
            break;
        case net::MessageType::StatusUpdate:
            if (auto u = net::decodeStatusUpdate(p)) m_statuses[u->entity] = *u;
            break;
        case net::MessageType::EntityAppearance:
            if (auto a = net::decodeEntityAppearance(p))
            {
                ++m_stats.appearances;
                m_appearances[a->id] = std::move(*a);
            }
            break;
        case net::MessageType::GatherProgress:
            if (auto g = net::decodeGatherProgress(p); g && g->state != net::GatherState::Active)
            {
                m_lastGather = *g;
                (g->state == net::GatherState::Done ? m_stats.gathersDone : m_stats.gathersCancelled)++;
                m_gathering = false;
                m_gatherTarget.reset();
            }
            break;
        case net::MessageType::BlockUpdate:
            if (auto b = net::decodeBlockUpdate(p))
            {
                ++m_stats.blockUpdates;
                if (m_blockUpdates.size() < 4096) m_blockUpdates.push_back(*b);
            }
            break;
        case net::MessageType::ColumnInfo:
            if (auto c = net::decodeColumnInfo(p)) (c->hasHashes ? m_stats.hashInfos : m_stats.generateTokens)++;
            break;
        case net::MessageType::ChunkData:
            if (auto c = net::decodeChunkData(p))
            {
                if (Chunk::deserialize(c->blob)) ++m_stats.chunkDatas;
                else ++m_stats.badChunks;
            }
            break;
        case net::MessageType::ColumnUnload:
            if (auto u = net::decodeColumnUnload(p)) m_stats.unloadedColumns += u->columns.size();
            break;
        case net::MessageType::ServerCorrection:
            if (auto c = net::decodeServerCorrection(p))
            {
                m_position = c->position;
                ++m_stats.corrections;
            }
            break;
        default: break;
    }
}

void BotClient::pickWaypoint()
{
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    const float a = unit(m_rng) * 6.2831853f;
    if (m_cfg.hub)
    {
        const float r = std::sqrt(unit(m_rng)) * m_cfg.hubRadius;
        m_waypoint = m_cfg.hubCentre + glm::vec2(std::cos(a), std::sin(a)) * r;
    }
    else
    {
        const float r = std::sqrt(unit(m_rng)) * m_cfg.spread;
        m_waypoint = glm::vec2(std::cos(a), std::sin(a)) * r;
    }
    m_sprint = unit(m_rng) < 0.3f;
}

void BotClient::thinkGather(double now)
{
    std::uniform_real_distribution<double> jitter(4.0, 10.0);
    if (m_gathering)
    {
        if (now > m_gatherTimeout)
        { // no answer: give up on this one
            m_gathering = false;
            m_gatherTarget.reset();
            m_nextGatherAt = now + jitter(m_rng);
        }
        m_pauseUntil = now + 0.2; // stand still while gathering
        return;
    }
    if (!m_gatherTarget)
    {
        if (now < m_nextGatherAt || !m_conn.welcome()) return;
        m_nextGatherAt = now + jitter(m_rng);
        m_gatherTarget = m_cfg.nodes->nearest(m_conn.welcome()->worldSeed, m_position, 24.0f);
        if (!m_gatherTarget) return;
    }
    const glm::vec2 node{static_cast<float>(m_gatherTarget->x) + 0.5f, static_cast<float>(m_gatherTarget->z) + 0.5f};
    const glm::vec2 here{m_position.x, m_position.z};
    if (glm::length(node - here) < 2.5f)
    {
        sendAction(net::ActionKind::GatherStart, {m_gatherTarget->x, m_gatherTarget->y, m_gatherTarget->z});
        ++m_stats.gathersStarted;
        m_gathering = true;
        m_gatherTimeout = now + 10.0;
        m_pauseUntil = now + 0.2;
    }
    else
    {
        m_waypoint = node;
    }
}

bool BotClient::thinkCombat(double now)
{
    // Pick a class once the server has said we need one.
    if (m_character && (m_character->flags & net::kCharNeedsClass) && !m_classChosen)
    {
        static const char* kClasses[] = {"fighter", "mage", "healer", "rogue"}; // Stage 14: the Rogue too
        sendAction(net::ActionKind::ChooseClass, {}, {kClasses[m_cfg.seed % 4]});
        m_classChosen = true;
    }
    const bool dead = m_self.state & net::kStateDead;
    if (dead && !m_wasDead) ++m_stats.deaths;
    m_wasDead = dead;
    if (dead)
    {
        if (now >= m_nextCast)
        {
            sendAction(net::ActionKind::Respawn);
            m_nextCast = now + 3.0;
        }
        return true;
    }
    // Nearest living creature within 60 m.
    net::NetId foe = 0;
    float best = 60.0f;
    for (const auto& [id, kind] : m_kinds)
    {
        if (kind.first != net::EntityKind::Creature || !m_known.contains(id)) continue;
        const auto st = m_entityState.find(id);
        if (st != m_entityState.end() && (st->second & net::kStateDead)) continue;
        const auto pos = m_entityPos.find(id);
        if (pos == m_entityPos.end()) continue;
        const float d = glm::length(glm::vec2(pos->second.x - m_position.x, pos->second.z - m_position.z));
        if (d < best)
        {
            best = d;
            foe = id;
        }
    }
    if (!foe) return false;
    const glm::vec3 at = m_entityPos[foe];
    // Stage 14: every 20 s a Rogue hides and holds its attacks for 4 s (its next strike ends it), so
    // load tests carry hidden players. It waits for its cast slot (the global cooldown), and a refused
    // hide (cooldown, stamina) is tried again 2 s later.
    if (m_character && m_character->cls == ItemDatabase::hashId("rogue") && now >= m_nextHide && now >= m_nextCast)
    {
        if (m_hideRetry) m_nextHide = now + 2.0, m_hideRetry = false;
        else
        {
            m_hideSeq = sendCast("hide", m_position + glm::vec3(0.0f, 1.62f, 0.0f), {0.0f, 0.0f, -1.0f});
            m_nextHide = now + 20.0;
            m_hideUntil = now + 4.0;
            m_nextCast = now + 1.2;
        }
    }
    const glm::vec2 d{at.x - m_position.x, at.z - m_position.z};
    m_yaw = std::atan2(d.x, -d.y);
    const bool ranged = m_character && m_character->cls == ItemDatabase::hashId("mage");
    const float want = ranged ? 10.0f : 2.0f;
    if (best > want) m_waypoint = {at.x, at.z};
    else m_pauseUntil = now + 0.15; // in range: stand and fight
    // Dodge a telegraphed swing once.
    if ((m_entityState[foe] & net::kStateWindup) && best < 3.5f && m_self.stamina >= 25 && m_dodgedWindupOf != foe)
    {
        pulseButtons(net::kButtonDodge);
        m_dodgedWindupOf = foe;
    }
    if (!(m_entityState[foe] & net::kStateWindup)) m_dodgedWindupOf = 0;
    // Rotation: the basic attack, then the class's first ability, alternating.
    if (now >= m_nextCast && now >= m_hideUntil && best <= want + 1.0f)
    {
        const char* ability = "strike";
        if (m_character && m_character->abilities.size() > 3 && (m_rotation++ % 2))
        {
            // Known list: the three weapon basics first, then class abilities in grant order.
            const u32 h = m_character->abilities[3];
            static const char* kFirst[] = {"cleave", "arcane_bolt", "smite", "stab"};
            for (const char* id : kFirst)
                if (ItemDatabase::hashId(id) == h) ability = id;
        }
        const glm::vec3 eye = m_position + glm::vec3(0.0f, 1.62f, 0.0f);
        glm::vec3 dir = at + glm::vec3(0.0f, 1.0f, 0.0f) - eye;
        if (glm::length(dir) < 1e-3f) dir = {0.0f, 0.0f, -1.0f};
        sendCast(ability, eye, glm::normalize(dir), foe);
        ++m_stats.casts;
        m_nextCast = now + 1.2;
    }
    return true;
}

void BotClient::think(double now)
{
    if (m_goal)
    { // tests: walk straight at a point
        const glm::vec2 d = glm::vec2(m_goal->x, m_goal->z) - glm::vec2(m_position.x, m_position.z);
        m_waypoint = {m_goal->x, m_goal->z};
        if (glm::length(d) > 0.01f) m_yaw = std::atan2(d.x, -d.y);
        return;
    }
    if (m_cfg.portal && m_realm == 0 && !(m_self.state & net::kStateDead))
    { // --dungeon: head for the portal
        m_waypoint = {m_cfg.portal->x, m_cfg.portal->z};
        const glm::vec2 d = m_waypoint - glm::vec2(m_position.x, m_position.z);
        if (glm::length(d) > 0.01f) m_yaw = std::atan2(d.x, -d.y);
        if (glm::length(d) < 0.8f) m_pauseUntil = now + 0.5; // stand in it
        return;
    }
    if (m_cfg.stationary) return; // stands still facing wherever it was told (setYaw)
    if (m_cfg.combat && thinkCombat(now))
    {
        if (now >= m_pauseUntil)
        {
            const glm::vec2 d = m_waypoint - glm::vec2(m_position.x, m_position.z);
            if (glm::length(d) > 0.01f) m_yaw = std::atan2(d.x, -d.y);
        }
        return;
    }
    if (m_cfg.nodes)
    {
        thinkGather(now);
        if (m_gatherTarget)
        {
            const glm::vec2 d = m_waypoint - glm::vec2(m_position.x, m_position.z);
            if (glm::length(d) > 0.01f) m_yaw = std::atan2(d.x, -d.y);
            return;
        }
    }
    const glm::vec2 here{m_position.x, m_position.z};
    if (glm::length(m_waypoint - here) < 3.0f || m_waypoint == glm::vec2(0.0f))
    {
        pickWaypoint();
        std::uniform_real_distribution<double> pause(0.0, 1.0);
        if (pause(m_rng) < 0.2) m_pauseUntil = now + 1.0 + pause(m_rng) * 2.0;
    }
    // Stuck detection: little progress for 1.5 s while trying to move -> jump, then give up.
    if (now >= m_progressCheck)
    {
        const bool moving = now >= m_pauseUntil;
        if (moving && glm::length(glm::vec2(m_position.x - m_progressFrom.x, m_position.z - m_progressFrom.z)) < 0.75f)
        {
            m_jumpUntil = now + 0.25;
            if (++m_stuckCount >= 3)
            {
                pickWaypoint();
                m_stuckCount = 0;
            }
        }
        else
        {
            m_stuckCount = 0;
        }
        m_progressFrom = m_position;
        m_progressCheck = now + 1.5;
    }
    const glm::vec2 d = m_waypoint - here;
    if (glm::length(d) > 0.01f) m_yaw = std::atan2(d.x, -d.y); // yaw 0 = north (-Z)
}

u32 BotClient::sendAction(net::ActionKind kind, std::vector<i32> ints, std::vector<std::string> strs)
{
    net::PlayerAction a;
    a.requestId = m_nextRequest++;
    a.kind = kind;
    a.ints = std::move(ints);
    a.strs = std::move(strs);
    m_conn.send(net::Channel::Control, net::encode(a), true);
    return a.requestId;
}

u32 BotClient::sendModCommand(const std::string& line)
{
    const net::ModCommand c{m_nextRequest++, line};
    m_conn.send(net::Channel::Control, net::encode(c), true);
    return c.requestId;
}

u32 BotClient::sendMail(net::MailSend m)
{
    m.requestId = m_nextRequest++;
    m_conn.send(net::Channel::Control, net::encode(m), true);
    return m.requestId;
}

std::optional<net::ActionResult> BotClient::result(u32 requestId) const
{
    auto it = m_results.find(requestId);
    if (it == m_results.end()) return std::nullopt;
    return it->second;
}

const net::EntityAppearance* BotClient::appearanceOf(net::NetId id) const
{
    auto it = m_appearances.find(id);
    return it == m_appearances.end() ? nullptr : &it->second;
}

std::optional<net::EntityKind> BotClient::kindOf(net::NetId id) const
{
    auto it = m_kinds.find(id);
    if (it == m_kinds.end()) return std::nullopt;
    return it->second.first;
}

u8 BotClient::flagsOf(net::NetId id) const
{
    auto it = m_entityFlags.find(id);
    return it == m_entityFlags.end() ? u8{0} : it->second;
}

std::optional<u32> BotClient::archetypeOf(net::NetId id) const
{
    auto it = m_kinds.find(id);
    if (it == m_kinds.end()) return std::nullopt;
    return it->second.second;
}

const net::StatusUpdate* BotClient::statusesOf(net::NetId id) const
{
    auto it = m_statuses.find(id);
    return it == m_statuses.end() ? nullptr : &it->second;
}

u32 BotClient::sendCast(const std::string& abilityId, const glm::vec3& origin, const glm::vec3& dir, net::NetId hint)
{
    net::CastRequest r;
    r.seq = m_nextCastSeq++;
    r.ability = ItemDatabase::hashId(abilityId);
    r.viewTick = m_lastServerTick;
    r.origin = origin;
    r.dir = dir;
    r.hint = hint;
    m_conn.send(net::Channel::Control, net::encode(r), true);
    return r.seq;
}

net::InputCommand BotClient::makeCommand(double now)
{
    net::InputCommand c;
    c.yaw = net::quantizeYaw16(m_yaw);
    c.buttons = m_heldButtons | m_pulseButtons;
    m_pulseButtons = 0;
    if (m_goal)
    { // tests: walk at the goal, stop on it
        if (glm::length(glm::vec2(m_goal->x - m_position.x, m_goal->z - m_position.z)) > 0.4f) c.moveY = 127;
        return c;
    }
    if (m_cfg.stationary) return c;
    if (now >= m_pauseUntil)
    {
        c.moveY = 127;
        if (m_sprint) c.buttons |= net::kButtonSprint;
    }
    if (now < m_jumpUntil) c.buttons |= net::kButtonJump;
    return c;
}

void BotClient::update(double now)
{
    m_conn.service(0);
    if (m_stats.lobbyAfter < 0.0 && m_conn.state() == net::ConnectionState::Lobby) m_stats.lobbyAfter = secondsSince(m_startedAt);
    if (m_stats.welcomeAfter < 0.0 && m_conn.state() == net::ConnectionState::Connected) m_stats.welcomeAfter = secondsSince(m_startedAt);
    for (const auto& msg : m_conn.takeMessagesWithChannels())
    {
        const auto type = net::peekType(msg.data);
        if (!type) continue;
        std::optional<net::RealmChange> change;
        switch (m_gate.filter(msg.channel, *type, msg.data, change))
        {
            case net::RealmGate::Verdict::NewRealm: enterRealm(*change); break;
            case net::RealmGate::Verdict::Process: handle(msg.data); break;
            default: break;
        }
    }
    if (m_conn.state() != net::ConnectionState::Connected) return;
    if (m_entityId == 0 && m_conn.welcome())
    {
        m_entityId = m_conn.welcome()->entityId;
        m_position = {m_conn.welcome()->spawnX, m_conn.welcome()->spawnY, m_conn.welcome()->spawnZ};
        m_yaw = m_conn.welcome()->spawnYaw;
        m_connectedAt = now;
        m_inputClock = now;
    }
    m_stats.connectedSeconds = now - m_connectedAt;
    think(now);

    // 60 Hz commands (catch up at most a few if the harness hitched), batches at 20 Hz.
    int produced = 0;
    while (now - m_inputClock >= kInputStep && produced < 4)
    {
        m_inputClock += kInputStep;
        const net::InputCommand last = m_recent.empty() ? net::InputCommand{} : m_recent.back();
        m_recent.push_back(makeCommand(now));
        const bool due = net::inputDue(++m_sinceSend, last, m_recent.back());
        if (m_recent.size() > net::kInputsRepeated) m_recent.erase(m_recent.begin());
        ++m_nextSeq;
        ++m_stats.commands;
        ++produced;
        if (due)
        {
            net::InputBatch b;
            b.firstSeq = m_nextSeq - static_cast<u32>(m_recent.size());
            b.cmds = m_recent;
            m_conn.send(net::Channel::State, net::encode(b), false);
            ++m_stats.batches;
            m_sinceSend = 0;
        }
    }
    if (now - m_inputClock > 0.5) m_inputClock = now; // long stall: don't try to replay it
}

} // namespace bq::sim
