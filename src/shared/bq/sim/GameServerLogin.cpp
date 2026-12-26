// Stage 16 milestones 2 and 3: Master Server logins and the character lobby
// (docs/stages/STAGE_16.md, docs/PERSISTENCE.md#master-server-logins).
// With AuthMode::Master the host holds each hello until the Master Server says its session
// token is good. The player then waits in the lobby, where it lists, creates and deletes its
// characters, and enters the world with the one it selects.
#include "bq/sim/GameServer.h"

#include "bq/sim/AuditDetail.h"
#include "bq/core/Log.h"
#include "bq/net/MasterClient.h"
#include "bq/persist/IoThread.h"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <format>
#include <map>

namespace bq::sim
{
namespace
{
constexpr double kLobbyIdleSeconds = 15.0 * 60.0; // a player idle this long in the lobby is let go
constexpr int kKeepDeletedFromLevel = 10;          // deleted characters this level or more are kept...
constexpr i64 kKeepDeletedDays = 30;               // ...this long, for an admin to restore

// Names: letters, digits, spaces, '-' or '_', starting with a letter, no double spaces. A new one
// has 3-16 (milestone 11); an imported character keeps the one it has, up to 24.
constexpr size_t kNameMin = 3, kNameMax = 16;
std::optional<std::string> nameProblem(const std::string& name)
{
    if (name.size() < 2 || name.size() > 24) return std::format("A character's name is {} to {} characters long.", kNameMin, kNameMax); // older ones may be 2 to 24
    if (!std::isalpha(static_cast<unsigned char>(name.front()))) return "A character's name starts with a letter.";
    if (name.back() == ' ' || name.find("  ") != std::string::npos) return "A character's name can't end with a space or have two together.";
    for (unsigned char c : name)
        if (!std::isalnum(c) && c != ' ' && c != '-' && c != '_') return "A character's name uses letters, digits, spaces, '-' and '_'.";
    return std::nullopt;
}
} // namespace

bool GameServer::holdForLogin(const net::ConnectedClient& c)
{
    if (m_cfg.auth != AuthMode::Master) return false;
    PendingLogin pl;
    pl.since = m_now;
    if (loginBlocked(c.address)) pl.blocked = true; // milestone 11: refused without asking
    else if (!c.hello.sessionToken.empty() && m_cfg.master) pl.request = m_cfg.master->validateTokenAsync(c.hello.sessionToken);
    m_pendingLogins[c.clientId] = pl;
    return true;
}

void GameServer::pumpLogins(u64 tick)
{
    if (m_pendingLogins.empty() && m_lobby.empty()) return;
    using net::DisconnectReason;
    const auto refuse = [&](u32 clientId, DisconnectReason reason, std::string message)
    {
        BQ_LOG_INFO("server", "login refused for client {}: {} ({})", clientId, net::nameOf(reason), message);
        m_host.refuse(clientId, reason, std::move(message));
    };

    // Refused before asking: no token, or no login service.
    for (auto it = m_pendingLogins.begin(); it != m_pendingLogins.end();)
    {
        if (it->second.request != 0)
        {
            ++it;
            continue;
        }
        const net::ConnectedClient* c = m_host.client(it->first);
        if (c && c->held)
        {
            if (it->second.blocked) refuse(it->first, DisconnectReason::TooManyRequests, "Too many failed sign-ins from your address. Try again in a few minutes.");
            else if (!m_cfg.master) refuse(it->first, DisconnectReason::AuthFailed, "This server's login service isn't set up.");
            else refuse(it->first, DisconnectReason::AuthFailed, "This server needs you to sign in first.");
        }
        it = m_pendingLogins.erase(it);
    }

    if (m_cfg.master)
        for (auto& r : m_cfg.master->takeValidationResults())
        {
            const auto it = std::find_if(m_pendingLogins.begin(), m_pendingLogins.end(), [&](const auto& kv)
            { return kv.second.request == r.requestId; });
            if (it == m_pendingLogins.end()) continue; // the client left while it was checked
            const u32 clientId = it->first;
            m_pendingLogins.erase(it);
            const net::ConnectedClient* c = m_host.client(clientId);
            if (!c || !c->held) continue;
            if (!r.error.empty())
            {
                BQ_LOG_WARN("server", "the login service failed for client {}: {}", clientId, r.error);
                refuse(clientId, DisconnectReason::AuthFailed, "The login service couldn't be reached. Try again in a moment.");
                continue;
            }
            if (!r.valid)
            {
                if (r.reason != "banned") loginFailed(c->address);
                if (r.reason == "expired") refuse(clientId, DisconnectReason::TokenExpired, "Your sign-in has expired. Sign in again.");
                else if (r.reason == "banned") refuse(clientId, DisconnectReason::AuthFailed, "This account can't sign in.");
                else refuse(clientId, DisconnectReason::AuthFailed, "Your sign-in wasn't accepted. Sign in again.");
                continue;
            }
            if (auto banned = banRefusal(r.playerId, c->address)) // milestone 8
            {
                refuse(clientId, banned->reason, std::move(banned->message));
                continue;
            }
            rememberAddress(r.playerId, c->address);
            m_logins[clientId] = LoginIdentity{r.playerId, r.displayName};
            if (m_io)
                m_io->post([id = r.playerId, name = r.displayName](persist::Database& db)
                { persist::store::upsertPlayerAccount(db, id, name); });
            BQ_LOG_INFO("server", "client {} signed in as Master Server player {} ({})", clientId, r.playerId, r.displayName);
            // Milestone 3: into the lobby, with the player's characters.
            m_host.openLobby(clientId);
            m_lobby[clientId] = m_now;
            sendCharacterList(clientId);
        }
    (void)tick;

    // The lobby: gone, or idle too long.
    for (auto it = m_lobby.begin(); it != m_lobby.end();)
    {
        const net::ConnectedClient* c = m_host.client(it->first);
        if (!c || !c->lobby)
        {
            if (!c || !c->active) m_logins.erase(it->first);
            it = m_lobby.erase(it);
            continue;
        }
        if (m_now - it->second > kLobbyIdleSeconds)
        {
            m_host.refuse(it->first, DisconnectReason::Timeout, "You were in character select too long.");
            m_logins.erase(it->first);
            it = m_lobby.erase(it);
            continue;
        }
        ++it;
    }

    // Gone while waiting, or waited too long.
    for (auto it = m_pendingLogins.begin(); it != m_pendingLogins.end();)
    {
        const net::ConnectedClient* c = m_host.client(it->first);
        if (!c || !c->held)
        {
            it = m_pendingLogins.erase(it);
            continue;
        }
        if (m_now - it->second.since > m_cfg.loginTimeoutSeconds)
        {
            refuse(it->first, DisconnectReason::AuthFailed, "The login service didn't answer in time. Try again in a moment.");
            it = m_pendingLogins.erase(it);
            continue;
        }
        ++it;
    }
}

// A checked login's character, selected in the lobby: its own, and not already in the world.
std::optional<net::ServerHost::Refusal> GameServer::validateMasterLogin(const net::ConnectedClient& c, const std::string& key)
{
    using net::DisconnectReason;
    using Refusal = net::ServerHost::Refusal;
    const auto login = m_logins.find(c.clientId);
    if (login == m_logins.end()) return Refusal{DisconnectReason::AuthFailed, "Sign in through the Master Server first."};
    const auto it = m_accounts.find(key);
    if (it == m_accounts.end()) return Refusal{DisconnectReason::BadMessage, "Choose a character first."};
    // Another player's, or a key file's nobody has claimed yet (CharacterClaim).
    if (it->second.ownerPlayerId != login->second.playerId)
        return Refusal{DisconnectReason::NameTaken, std::format("The name {} belongs to another player", c.name)};
    for (const auto& [_, p] : m_players)
        if (p.account == key && !p.leaving()) return Refusal{DisconnectReason::AlreadyOnline, std::format("{} is already in the world", c.name)};
    return std::nullopt;
}

std::pair<std::string, int> GameServer::classAndLevelOf(const std::string& key) const
{
    if (const auto it = m_characters.find(key); it != m_characters.end()) return {it->second.cls, it->second.level};
    if (m_dbRead)
        if (const auto rec = persist::store::loadCharacter(*m_dbRead, key)) return {rec->cls, rec->level};
    // Not played yet: what it will start as.
    const auto choice = m_startChoices.find(key);
    return {choice != m_startChoices.end() ? choice->second.cls : std::string(), std::max(1, m_cfg.startLevel)};
}

// Milestone 4: how the select screen draws a character: its look and the gear it wears.
std::vector<u8> GameServer::lobbyAppearance(const std::string& key) const
{
    if (const auto online = m_byAccount.find(key); online != m_byAccount.end())
        if (const auto p = m_players.find(online->second); p != m_players.end() && !p->second.appearance.empty())
            return p->second.appearance;
    net::EntityAppearance a;
    a.id = 1; // no entity: the lobby's own (an EntityAppearance names one)
    std::optional<persist::CharacterRecord> rec;
    if (const auto it = m_characters.find(key); it != m_characters.end()) rec = it->second;
    else if (m_dbRead) rec = persist::store::loadCharacter(*m_dbRead, key);
    if (rec)
    {
        Inventory worn;
        for (const auto& [ref, content] : rec->inventory)
            if (ref >= kEquipBase && ref < kEquipBase + kEquipSlots)
                if (const auto* g = std::get_if<GearInstance>(&content); g && m_content.items.gear(g->gear)) worn.set(ref, content);
        a = net::appearanceOf(1, worn, 0, 0.0f);
        if (!rec->lookJson.empty() && !m_content.appearance.empty()) a.look = m_content.appearance.deserializeLookJson(rec->lookJson);
    }
    if (!a.look)
        if (const auto choice = m_startChoices.find(key); choice != m_startChoices.end()) a.look = choice->second.look;
    if (a.slots.empty() && !a.look) return {};
    return net::encode(a);
}

void GameServer::sendCharacterList(u32 clientId)
{
    const auto login = m_logins.find(clientId);
    if (login == m_logins.end()) return;
    net::CharacterList list;
    list.maxSlots = static_cast<u8>(std::min<u32>(m_cfg.maxCharacters, 255));
    // In the order they were made.
    std::vector<const persist::AccountRecord*> mine;
    for (const auto& [key, a] : m_accounts)
        if (a.ownerPlayerId == login->second.playerId) mine.push_back(&a);
    std::sort(mine.begin(), mine.end(), [](const auto* a, const auto* b)
    { return a->created != b->created ? a->created < b->created : a->key < b->key; });
    for (const auto* a : mine)
    {
        const auto [cls, level] = classAndLevelOf(a->key);
        list.characters.push_back({a->key, a->display, cls, static_cast<u16>(std::clamp(level, 1, 65535)), lobbyAppearance(a->key)});
    }
    m_host.send(clientId, net::Channel::Control, net::encode(list));
}

// What stops a character being deleted: things others depend on, which the player settles first.
std::optional<std::string> GameServer::deleteBlocker(const std::string& key) const
{
    if (m_companyOf.contains(key)) return "Leave its company first.";
    for (const auto& [_, l] : m_listings)
        if (l.seller == key) return "Take down its market listings first.";
    for (const auto& [_, st] : m_stalls)
        if (st.renter == key) return "Give up its Bazaar stall first.";
    for (const auto& [_, m] : m_mail)
        if (m.to == key && (m.gold > 0 || !m.items.empty())) return "Take the gold and items out of its mail first.";
    for (const auto& [_, party] : m_parties)
        if (std::find(party.members.begin(), party.members.end(), key) != party.members.end()) return "Leave its party first.";
    return std::nullopt;
}

void GameServer::handleLobbyMessage(u32 clientId, net::MessageType type, std::span<const u8> data)
{
    using net::DisconnectReason;
    const auto login = m_logins.find(clientId);
    if (login == m_logins.end()) return;
    const std::string player = login->second.playerId;
    const auto answer = [&](bool ok, std::string message, DisconnectReason reason = DisconnectReason::Unknown)
    {
        net::CharacterActionResult r;
        r.ok = ok;
        r.message = std::move(message);
        r.reason = reason;
        m_host.send(clientId, net::Channel::Control, net::encode(r));
        if (ok) sendCharacterList(clientId);
    };
    const auto mine = [&](const std::string& key) -> const persist::AccountRecord*
    {
        const auto it = m_accounts.find(key);
        return it != m_accounts.end() && it->second.ownerPlayerId == player ? &it->second : nullptr;
    };

    switch (type)
    {
        case net::MessageType::CharacterCreate:
        {
            const auto m = net::decodeCharacterCreate(data);
            if (!m) return answer(false, "That request was malformed.", DisconnectReason::BadMessage);
            if (const auto problem = nameProblem(m->name)) return answer(false, *problem, DisconnectReason::BadMessage);
            const std::string key = persist::foldName(m->name);
            // A name nobody has claimed (imported from Stage 4 files) goes to the first player who
            // asks for it, as the first key file claims it in key mode.
            const auto existing = m_accounts.find(key);
            const bool unclaimed = existing != m_accounts.end() && existing->second.keyHash.empty() && existing->second.ownerPlayerId.empty();
            if ((existing != m_accounts.end() && !unclaimed) || npcSeller(key))
                return answer(false, std::format("The name {} is taken.", m->name), DisconnectReason::NameTaken);
            if (!unclaimed) // milestone 11
            {
                if (m->name.size() < kNameMin || m->name.size() > kNameMax)
                    return answer(false, std::format("A character's name is {} to {} characters long.", kNameMin, kNameMax), DisconnectReason::BadMessage);
                if (const auto why = newNameProblem(m->name)) return answer(false, *why, DisconnectReason::NameTaken);
            }
            const auto owned = std::count_if(m_accounts.begin(), m_accounts.end(), [&](const auto& kv)
            { return kv.second.ownerPlayerId == player; });
            if (owned >= static_cast<std::ptrdiff_t>(m_cfg.maxCharacters))
                return answer(false, std::format("You have {} characters on this server, the most it allows.", owned), DisconnectReason::CharacterLimit);
            // Milestone 4: a starter class and a look (tidied to what the catalog offers players).
            StartChoice choice;
            if (!m->cls.empty())
            {
                const ClassDef* c = m_content.combat.cls(m->cls);
                if (!c || c->tier != 1) return answer(false, "Choose one of the starting classes.", DisconnectReason::BadMessage);
                choice.cls = c->id;
            }
            if (!m->appearance.empty())
            {
                const auto look = net::decodeEntityAppearance(m->appearance);
                if (!look) return answer(false, "That request was malformed.", DisconnectReason::BadMessage);
                if (look->look && !m_content.appearance.empty()) choice.look = m_content.appearance.sanitize(*look->look);
            }
            persist::AccountRecord a = unclaimed ? existing->second : persist::AccountRecord{key, m->name, {}, {}, static_cast<i64>(std::time(nullptr)), 0, {}};
            a.ownerPlayerId = player;
            if (!a.created) a.created = static_cast<i64>(std::time(nullptr));
            m_accounts[key] = a;
            if (m_io)
                m_io->post([a](persist::Database& db)
                { persist::store::upsertAccount(db, a); });
            if (!choice.cls.empty() || choice.look)
            {
                m_startChoices[key] = std::move(choice);
                saveStartChoices();
            }
            BQ_LOG_INFO("server", "{}: {} character for Master Server player {} ({} of {})", a.display, unclaimed ? "claimed an imported" : "new", player, owned + 1, m_cfg.maxCharacters);
            audit("created", key, {}, auditDetail({{"name", a.display}, {"account", player}}));
            return answer(true, std::format("{} is ready.", a.display));
        }
        case net::MessageType::CharacterClaim:
        {
            // Milestone 7: a character made with a key file, moved to this player for good. Whoever
            // has the key file is its owner (ADR-0023).
            const auto m = net::decodeCharacterClaim(data);
            if (!m) return answer(false, "That request was malformed.", DisconnectReason::BadMessage);
            const std::string key = persist::foldName(m->name);
            const auto it = m_accounts.find(key);
            if (it == m_accounts.end() || npcSeller(key))
                return answer(false, std::format("This server has no character named {}.", m->name), DisconnectReason::BadMessage);
            persist::AccountRecord a = it->second;
            if (a.ownerPlayerId == player) return answer(false, std::format("{} is already yours.", a.display), DisconnectReason::BadMessage);
            if (!a.ownerPlayerId.empty()) return answer(false, std::format("{} belongs to another player.", a.display), DisconnectReason::NameTaken);
            // Imported and never played with a key: there is nothing to check a key against.
            if (a.keyHash.empty())
                return answer(false, std::format("No key file has claimed {}. Create a character with that name to take it.", a.display), DisconnectReason::BadMessage);
            if (persist::hashAccountKey(a.salt, m->accountKey) != a.keyHash)
            {
                BQ_LOG_WARN("server", "Master Server player {} tried to claim {} with the wrong key", player, a.display);
                return answer(false, std::format("That key file isn't {}'s.", a.display), DisconnectReason::NameTaken);
            }
            if (const auto ban = m_bans.find("c:" + key); ban != m_bans.end() && ban->second.active(static_cast<i64>(std::time(nullptr))))
                return answer(false, std::format("{} is banned from this server.", a.display), DisconnectReason::Banned);
            if (m_byAccount.contains(key)) return answer(false, std::format("{} is in the world.", a.display), DisconnectReason::AlreadyOnline);
            const auto owned = std::count_if(m_accounts.begin(), m_accounts.end(), [&](const auto& kv)
            { return kv.second.ownerPlayerId == player; });
            if (owned >= static_cast<std::ptrdiff_t>(m_cfg.maxCharacters))
                return answer(false, std::format("You have {} characters on this server, the most it allows.", owned), DisconnectReason::CharacterLimit);
            // Everything else is kept by the character's name, so only the owner changes. The key
            // is forgotten: it no longer opens the character.
            a.ownerPlayerId = player;
            a.keyHash.clear();
            a.salt.clear();
            m_accounts[key] = a;
            moveModeration(key, player); // milestone 8
            if (m_io)
                m_io->post([a](persist::Database& db)
                { persist::store::upsertAccount(db, a); });
            BQ_LOG_INFO("server", "{}: moved from a key file to Master Server player {} ({} of {})", a.display, player, owned + 1, m_cfg.maxCharacters);
            audit("claimed", key, {}, auditDetail({{"name", a.display}, {"account", player}}));
            return answer(true, std::format("{} is yours now.", a.display));
        }
        case net::MessageType::CharacterDelete:
        {
            const auto m = net::decodeCharacterDelete(data);
            if (!m) return answer(false, "That request was malformed.", DisconnectReason::BadMessage);
            const std::string key = persist::foldName(m->key);
            const auto* a = mine(key);
            if (!a) return answer(false, "That isn't one of your characters.", DisconnectReason::NameTaken);
            if (m_byAccount.contains(key)) return answer(false, std::format("{} is in the world.", a->display), DisconnectReason::AlreadyOnline);
            if (const auto blocker = deleteBlocker(key)) return answer(false, std::format("{} can't be deleted yet. {}", a->display, *blocker), DisconnectReason::BadMessage);
            const std::string display = a->display;
            const auto [cls, level] = classAndLevelOf(key);
            const bool keep = level >= kKeepDeletedFromLevel;
            m_accounts.erase(key);
            m_characters.erase(key);
            if (m_startChoices.erase(key)) saveStartChoices();
            std::erase_if(m_mail, [&](const auto& kv)
            { return kv.second.to == key; });
            if (m_io)
                m_io->post([player, key, keep, purgeAt = static_cast<i64>(std::time(nullptr)) + kKeepDeletedDays * 86400](persist::Database& db)
                {
                    std::string err;
                    if (keep && !persist::store::archiveCharacter(db, key, purgeAt, &err))
                        BQ_LOG_ERROR("server", "keeping deleted character {} failed: {}", key, err);
                    if (!persist::store::deleteCharacterForPlayer(db, player, key, &err))
                        BQ_LOG_ERROR("server", "deleting character {} failed: {}", key, err);
                });
            BQ_LOG_INFO("server", "{} (level {}) deleted by Master Server player {}{}", display, level, player, keep ? ", kept 30 days" : "");
            audit("deleted", key, {}, auditDetail({{"name", display}, {"level", level}, {"account", player}, {"kept", keep}}));
            return answer(true, std::format("{} is deleted.", display));
        }
        case net::MessageType::CharacterSelect:
        {
            const auto m = net::decodeCharacterSelect(data);
            if (!m) return answer(false, "That request was malformed.", DisconnectReason::BadMessage);
            const auto* a = mine(persist::foldName(m->key));
            if (!a) return answer(false, "That isn't one of your characters.", DisconnectReason::NameTaken);
            if (isPlaying(a->key)) return answer(false, std::format("{} is already in the world.", a->display), DisconnectReason::AlreadyOnline);
            m_lobby.erase(clientId);
            m_host.admit(clientId, m_serviceTick, a->display);
            return;
        }
        default: return; // nothing else is read in the lobby
    }
}

} // namespace bq::sim
