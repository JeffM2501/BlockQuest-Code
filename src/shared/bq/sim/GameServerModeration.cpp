// Stage 16 milestone 8: roles, moderators' commands, mutes and bans (docs/MODERATION.md).
// Every command arrives as one line and is checked here against the role of whoever sent it; the
// server itself (--grant-admin, and the console) runs the same lines as Role::Server.
#include "bq/sim/GameServer.h"

#include "bq/sim/AuditDetail.h"
#include "bq/core/Log.h"
#include "bq/core/UtcText.h"
#include "bq/net/SocialMessages.h"
#include "bq/persist/IoThread.h"
#include "bq/script/ScriptHost.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <ctime>
#include <format>
#include <map>

namespace bq::sim
{
namespace
{

constexpr i64 kModBanSeconds = 3 * 86400;       // the longest ban a mod may give or lift
constexpr int kMaxBanDays = 3650;
constexpr int kMaxMuteMinutes = 60 * 24 * 365;
constexpr size_t kMaxReason = 120;
constexpr size_t kMaxLine = 400;                // of a system chat line

i64 unixNow() { return static_cast<i64>(std::time(nullptr)); }

std::string timeText(i64 at) { return utcText(at); }

std::string untilText(i64 until) { return until == 0 ? std::string("for good") : "until " + timeText(until); }

std::string_view trimmed(std::string_view s)
{
    while (!s.empty() && s.front() == ' ') s.remove_prefix(1);
    while (!s.empty() && s.back() == ' ') s.remove_suffix(1);
    return s;
}

// The first word, and what follows it.
std::pair<std::string_view, std::string_view> word(std::string_view s)
{
    s = trimmed(s);
    const size_t end = s.find(' ');
    if (end == std::string_view::npos) return {s, {}};
    return {s.substr(0, end), trimmed(s.substr(end))};
}

std::string lower(std::string_view s)
{
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::optional<int> number(std::string_view s)
{
    int v = 0;
    const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc() || p != s.data() + s.size()) return std::nullopt;
    return v;
}

std::string reasonOf(std::string_view s) { return net::sanitizeChat(s.substr(0, kMaxReason)); }

const char* nameOf(GameServer::Role r)
{
    switch (r)
    {
        case GameServer::Role::Player: return "player";
        case GameServer::Role::Mod: return "mod";
        case GameServer::Role::Admin: return "admin";
        case GameServer::Role::Server: return "server";
    }
    return "player";
}

} // namespace

// ---- who holds what ---------------------------------------------------------------------------

std::string GameServer::holderOf(const std::string& account) const
{
    if (const auto it = m_accounts.find(account); it != m_accounts.end() && !it->second.ownerPlayerId.empty()) return it->second.ownerPlayerId;
    return "c:" + account;
}

GameServer::Role GameServer::roleOf(const std::string& holder) const
{
    const auto it = m_roles.find(holder);
    return it == m_roles.end() ? Role::Player : it->second;
}

void GameServer::loadModeration()
{
    const i64 now = unixNow();
    for (const auto& r : persist::store::loadRoles(*m_dbRead))
    {
        if (r.role == "admin") m_roles[r.holder] = Role::Admin;
        else if (r.role == "mod") m_roles[r.holder] = Role::Mod;
    }
    for (auto& a : persist::store::loadAddresses(*m_dbRead)) m_lastAddress[a.holder] = std::move(a.address);
    // On the writer's connection: it also clears the ones that have ended.
    std::vector<persist::PunishmentRecord> all;
    m_io->post([&all, now](persist::Database& db)
    { all = persist::store::loadPunishments(db, now); });
    m_io->flush();
    for (auto& p : all) (p.kind == "ban" ? m_bans : m_mutes)[p.holder] = std::move(p);
    if (!m_roles.empty() || !m_bans.empty() || !m_mutes.empty())
        BQ_LOG_INFO("mod", "{} moderator(s), {} ban(s), {} mute(s)", m_roles.size(), m_bans.size(), m_mutes.size());
}

const persist::PunishmentRecord* GameServer::activeMute(const std::string& account) const
{
    const auto it = m_mutes.find(holderOf(account));
    return it != m_mutes.end() && it->second.active(unixNow()) ? &it->second : nullptr;
}

std::string GameServer::mutedText(const Player& p) const
{
    const auto* m = activeMute(p.account);
    if (!m) return {};
    return std::format("You're muted {}: no chat, mail or trade requests.{}", untilText(m->until), m->reason.empty() ? "" : " Reason: " + m->reason);
}

void GameServer::rememberAddress(const std::string& holder, const std::string& address)
{
    if (holder.empty() || address.empty()) return;
    std::string& last = m_lastAddress[holder];
    if (last == address) return;
    last = address;
    if (m_io)
        m_io->post([a = persist::AddressRecord{holder, address, unixNow()}](persist::Database& db)
        { persist::store::saveAddress(db, a); });
}

std::optional<net::ServerHost::Refusal> GameServer::banRefusal(const std::string& holder, const std::string& address) const
{
    const i64 now = unixNow();
    const persist::PunishmentRecord* ban = nullptr;
    bool byAddress = false;
    if (const auto it = m_bans.find(holder); it != m_bans.end() && it->second.active(now)) ban = &it->second;
    // By address: whoever else comes from there. Moderators aren't caught by one, so a ban can't
    // lock its giver out. A loopback address says nothing about who it is (a tunnel, or the host).
    else if (roleOf(holder) == Role::Player && !address.empty() && (m_cfg.banLoopback || !net::isLoopback(address)))
        for (const auto& [_, b] : m_bans)
            if (b.address == address && b.active(now))
            {
                ban = &b;
                byAddress = true;
                break;
            }
    if (!ban) return std::nullopt;
    return net::ServerHost::Refusal{net::DisconnectReason::Banned,
        std::format("{} banned from this server {}.{}", byAddress ? "Your address is" : "You're", untilText(ban->until),
            ban->reason.empty() ? "" : " Reason: " + ban->reason)};
}

// Milestone 7's claim: the character's key-file holder becomes the signed-in player. A mute goes
// along (the longer one stays), a role doesn't: admins grant those to the player.
void GameServer::moveModeration(const std::string& account, const std::string& playerId)
{
    const std::string old = "c:" + account;
    if (const auto it = m_mutes.find(old); it != m_mutes.end())
    {
        persist::PunishmentRecord m = it->second;
        m_mutes.erase(it);
        m.holder = playerId;
        const auto mine = m_mutes.find(playerId);
        const bool longer = mine == m_mutes.end() || (mine->second.until != 0 && (m.until == 0 || m.until > mine->second.until));
        if (longer) m_mutes[playerId] = m;
        if (m_io)
            m_io->post([old, m, longer](persist::Database& db)
            {
                persist::store::erasePunishment(db, "mute", old);
                if (longer) persist::store::savePunishment(db, m);
            });
    }
    m_roles.erase(old);
    m_lastAddress.erase(old);
    if (m_io)
        m_io->post([old](persist::Database& db)
        {
            persist::store::saveRole(db, {old, {}, {}, 0});
            persist::store::eraseAddress(db, old);
        });
}

// ---- commands ---------------------------------------------------------------------------------

// The character a command names, and the rest of the line. Names may have spaces, so the longest
// run of words that is a character's name wins; quotes settle it.
std::optional<std::pair<std::string, std::string>> GameServer::namedCharacter(std::string_view text) const
{
    text = trimmed(text);
    if (text.starts_with('"'))
    {
        const size_t end = text.find('"', 1);
        if (end == std::string_view::npos) return std::nullopt;
        const std::string key = persist::foldName(std::string(trimmed(text.substr(1, end - 1))));
        if (!m_accounts.contains(key)) return std::nullopt;
        return std::pair{key, std::string(trimmed(text.substr(end + 1)))};
    }
    for (size_t end = text.size(); end > 0;)
    {
        const std::string key = persist::foldName(std::string(trimmed(text.substr(0, end))));
        if (m_accounts.contains(key)) return std::pair{key, std::string(trimmed(text.substr(end)))};
        const size_t space = text.rfind(' ', end - 1);
        if (space == std::string_view::npos) break;
        end = space;
    }
    return std::nullopt;
}

void GameServer::handleModCommand(Player& p, const net::ModCommand& m)
{
    const ModReply r = runModCommand({p.name, roleOf(holderOf(p.account)), &p}, m.line);
    for (const auto& l : r.lines) systemChat(p, l);
    m_host.send(p.clientId, net::Channel::Control, net::encode(net::ActionResult{m.requestId, r.ok, r.message}), true);
}

GameServer::ModReply GameServer::runModCommand(const ModActor& by, std::string_view line)
{
    const auto no = [](std::string why)
    { return ModReply{false, std::move(why), {}}; };
    std::string target; // the character it named, for the audit log
    const auto yes = [&](std::string what)
    {
        audit("mod", by.player ? by.player->account : std::string(), target, auditDetail({{"command", line}, {"role", nameOf(by.role)}, {"result", what}}));
        BQ_LOG_INFO("mod", "{} ({}) {}: {}", by.name, nameOf(by.role), line, what);
        return ModReply{true, std::move(what), {}, true};
    };

    const auto [first, rest] = word(line);
    const std::string cmd = lower(first);
    static const std::map<std::string, Role, std::less<>> kNeeds{{"kick", Role::Mod}, {"mute", Role::Mod}, {"unmute", Role::Mod}, {"ban", Role::Mod},
        {"unban", Role::Mod}, {"announce", Role::Mod}, {"tp", Role::Mod}, {"summon", Role::Mod}, {"inspect", Role::Mod}, {"gm", Role::Mod},
        {"audit", Role::Mod}, {"role", Role::Admin}, {"reload", Role::Admin}, {"restore", Role::Admin},
        {"help", Role::Server}, {"players", Role::Server}, {"save", Role::Server}, {"shutdown", Role::Server}};
    const auto needs = kNeeds.find(cmd);
    if (needs == kNeeds.end()) return no("There is no command " + cmd.substr(0, 24));
    if (by.role < needs->second)
    {
        BQ_LOG_WARN("mod", "{} ({}) may not use {}", by.name, nameOf(by.role), cmd);
        return no(needs->second == Role::Server ? "Only the server's console can do that" : needs->second == Role::Admin ? "Only admins can do that" :
                                                                                                                           "Only moderators can do that");
    }

    // ---- without a character ----
    if (cmd == "announce")
    {
        const std::string text = net::sanitizeChat(rest);
        if (text.empty()) return no("Use: /announce text");
        announceAll(text);
        return yes("Announced");
    }
    if (cmd == "help") return {true, "Commands:", consoleHelp()};
    if (cmd == "players") return {true, std::format("{} player{} on", m_players.size(), m_players.size() == 1 ? "" : "s"), playerLines()};
    if (cmd == "save") return saveNow();
    if (cmd == "shutdown")
    {
        const ModReply r = planShutdown(lower(rest));
        return r.ok ? yes(r.message) : r;
    }
    if (cmd == "reload")
    {
        if (!m_scripts) return no("This server runs no scripts");
        const auto [loaded, failed] = loadScripts();
        if (failed) return no(std::format("{} scripts reloaded, {} failed: see the server log", loaded, failed));
        return yes(std::format("{} scripts reloaded", loaded));
    }
    if (cmd == "restore") // a deleted character has no account, so namedCharacter can't find it
    {
        if (rest.empty()) return no("Use: /restore name");
        if (!m_io) return no("This server saves nothing");
        std::string_view typed = rest;
        if (typed.size() > 1 && typed.front() == '"' && typed.back() == '"') typed = trimmed(typed.substr(1, typed.size() - 2));
        const std::string key = persist::foldName(std::string(typed));
        if (m_accounts.contains(key)) return no(displayNameOf(key) + " is a character now: the name must be free first");
        std::string err;
        std::optional<persist::AccountRecord> back;
        int level = 0;
        m_io->post([&](persist::Database& db)
        {
            std::optional<persist::DeletedCharacter> newest;
            for (auto& d : persist::store::listDeletedCharacters(db)) // oldest first
                if (d.key == key) newest = std::move(d);
            if (!newest) err = "No deleted character of that name is kept (level 10 or more, for 30 days)";
            else if (persist::store::restoreDeletedCharacter(db, newest->id, &err))
            {
                level = newest->level;
                for (auto& a : persist::store::loadAccounts(db))
                    if (a.key == key) back = std::move(a);
            }
        });
        m_io->flush(); // waits for the disk: rare, and the answer needs it
        if (!back) return no(err.empty() ? "The character couldn't be restored: see the server log" : err);
        target = key;
        const std::string owner = back->ownerPlayerId, display = back->display;
        m_accounts[key] = std::move(*back);
        for (const auto& [client, login] : m_logins) // choosing a character: it appears at once
            if (login.playerId == owner && m_lobby.contains(client)) sendCharacterList(client);
        return yes(std::format("Restored {} (level {})", display, level));
    }
    if (cmd == "gm")
    {
        if (!by.player) return no("Only a player can wear the [GM] tag");
        const std::string to = lower(rest);
        if (to != "on" && to != "off") return no("Use: /gm on or /gm off");
        by.player->gm = to == "on";
        by.player->statsDirty = true; // the appearance goes out again
        return yes(by.player->gm ? "Players now see you as [GM]" : "Your [GM] tag is off");
    }

    if (cmd == "audit")
    {
        static const std::string use = "Use: /audit name [kind] [days]";
        if (rest.empty()) return no(use);
        if (!m_io) return no("This server saves nothing, so it keeps no audit log");
        persist::AuditQuery q;
        int days = m_cfg.auditDays;
        // An option after the name: days, or a kind (or how several begin: "mail").
        const auto option = [&](std::string_view w)
        {
            const std::string k = lower(w);
            int n = 0;
            if (const auto [end, err] = std::from_chars(k.data(), k.data() + k.size(), n); err == std::errc{} && end == k.data() + k.size() && n > 0)
            {
                days = std::min(n, m_cfg.auditDays);
                return true;
            }
            const auto& kinds = auditKinds();
            if (k.empty() || std::none_of(kinds.begin(), kinds.end(), [&](const auto& x)
            { return x.starts_with(k); })) return false;
            q.kind = k;
            return true;
        };
        std::string shown;
        if (const auto named = namedCharacter(rest))
        {
            q.name = named->first;
            shown = displayNameOf(q.name);
            for (std::string_view left = named->second; !left.empty();)
            {
                const auto [w, after] = word(left);
                if (!option(w))
                {
                    std::string kinds;
                    for (const auto& k : auditKinds()) kinds += (kinds.empty() ? "" : ", ") + k;
                    return no(use + ". Kinds: " + kinds);
                }
                left = after;
            }
        }
        else
        {
            // Nobody has the name now, but a deleted character still has rows.
            std::string_view left = trimmed(rest);
            for (int i = 0; i < 2; ++i)
            {
                const size_t space = left.rfind(' ');
                if (space == std::string_view::npos || !option(left.substr(space + 1))) break;
                left = trimmed(left.substr(0, space));
            }
            if (left.size() > 1 && left.front() == '"' && left.back() == '"') left = left.substr(1, left.size() - 2);
            shown = std::string(left);
            q.name = persist::foldName(shown);
        }
        target = q.name;
        q.since = unixNow() - static_cast<i64>(days) * 86400;
        const std::string title = std::format("Audit of {}{}, {} day{}", shown, q.kind.empty() ? "" : ", " + q.kind, days, days == 1 ? "" : "s");
        askAudit(by.player ? by.player->clientId : 0, title, std::move(q));
        return yes("Searching the audit log for " + shown);
    }

    // ---- with one ----
    static const std::map<std::string, std::string, std::less<>> kUse{{"kick", "/kick name [reason]"}, {"mute", "/mute name minutes [reason]"},
        {"unmute", "/unmute name"}, {"ban", "/ban name days|perm [reason]"}, {"unban", "/unban name"}, {"tp", "/tp name"}, {"summon", "/summon name"},
        {"inspect", "/inspect name"}, {"role", "/role name player|mod|admin"}};
    const std::string use = "Use: " + kUse.at(cmd);
    if (rest.empty()) return no(use);
    const auto named = namedCharacter(rest);
    if (!named) return no("No character on this server has that name");
    const auto& [account, args] = *named;
    target = account;
    const std::string name = displayNameOf(account);
    const std::string holder = holderOf(account);
    const Role theirs = roleOf(holder);
    Player* online = playerByName(account);
    const i64 now = unixNow();
    // Kicks, mutes and bans go only to those below you.
    const auto outranked = [&]() -> std::string
    {
        if (by.player && by.player->account == account) return "That's you";
        if (theirs >= by.role) return std::format("{} is {}", name, theirs == Role::Admin ? "an admin" : "a moderator");
        return {};
    };
    // Every character of theirs that is in the world (an account may play more than one).
    const auto inWorld = [&]
    {
        std::vector<Player*> out;
        for (auto& [_, o] : m_players)
            if (holderOf(o.account) == holder) out.push_back(&o);
        return out;
    };

    if (cmd == "kick")
    {
        if (const auto why = outranked(); !why.empty()) return no(why);
        if (!online) return no(name + " is not online");
        const std::string reason = reasonOf(args);
        m_host.kick(online->clientId, net::DisconnectReason::Kicked,
            "A moderator disconnected you." + (reason.empty() ? std::string() : " Reason: " + reason));
        return yes("Disconnected " + name);
    }
    if (cmd == "mute" || cmd == "ban")
    {
        const bool ban = cmd == "ban";
        const auto [howLong, why] = word(args);
        const auto n = number(howLong);
        const bool perm = ban && lower(howLong) == "perm";
        if (!perm && (!n || *n < 1)) return no(use);
        if (!perm && *n > (ban ? kMaxBanDays : kMaxMuteMinutes)) return no(ban ? "Use perm for a ban that long" : "A mute lasts a year at most");
        if (const auto up = outranked(); !up.empty()) return no(up);
        const i64 seconds = perm ? 0 : static_cast<i64>(*n) * (ban ? 86400 : 60);
        auto& all = ban ? m_bans : m_mutes;
        if (ban && by.role == Role::Mod)
        {
            if (perm || seconds > kModBanSeconds) return no("Moderators can ban for up to 3 days. Ask an admin for longer");
            if (const auto it = all.find(holder); it != all.end() && it->second.active(now) && longBan(it->second))
                return no(name + " already has a longer ban, from an admin");
        }
        persist::PunishmentRecord r;
        r.kind = cmd;
        r.holder = holder;
        r.name = name;
        r.at = now;
        r.until = perm ? 0 : now + seconds;
        r.reason = reasonOf(why);
        r.by = by.name;
        if (ban)
        {
            const net::ConnectedClient* c = online ? m_host.client(online->clientId) : nullptr;
            if (c) r.address = c->address;
            else if (const auto a = m_lastAddress.find(holder); a != m_lastAddress.end()) r.address = a->second;
        }
        all[holder] = r;
        if (m_io)
            m_io->post([r](persist::Database& db)
            { persist::store::savePunishment(db, r); });
        if (!ban)
        {
            for (Player* o : inWorld())
            {
                systemChat(*o, mutedText(*o));
            }
            return yes(std::format("Muted {} {}", name, untilText(r.until)));
        }
        const std::string text = std::format("You're banned from this server {}.{}", untilText(r.until), r.reason.empty() ? "" : " Reason: " + r.reason);
        for (Player* o : inWorld()) m_host.kick(o->clientId, net::DisconnectReason::Banned, text);
        for (const auto& [client, login] : m_logins) // choosing a character
            if (login.playerId == holder && m_lobby.contains(client)) m_host.kick(client, net::DisconnectReason::Banned, text);
        return yes(std::format("Banned {} {}", name, untilText(r.until)));
    }
    if (cmd == "unmute" || cmd == "unban")
    {
        const bool ban = cmd == "unban";
        auto& all = ban ? m_bans : m_mutes;
        const auto it = all.find(holder);
        if (it == all.end() || !it->second.active(now)) return no(std::format("{} isn't {}", name, ban ? "banned" : "muted"));
        if (ban && by.role == Role::Mod && longBan(it->second)) return no("Only an admin can lift that ban");
        all.erase(it);
        if (m_io)
            m_io->post([kind = std::string(ban ? "ban" : "mute"), holder](persist::Database& db)
            { persist::store::erasePunishment(db, kind, holder); });
        if (!ban)
            for (Player* o : inWorld()) systemChat(*o, "You're no longer muted.");
        return yes(std::format("{} is no longer {}", name, ban ? "banned" : "muted"));
    }
    if (cmd == "tp" || cmd == "summon")
    {
        if (!by.player) return no("Only a player can do that");
        if (!online) return no(name + " is not online");
        if (online == by.player) return no("That's you");
        if (cmd == "tp")
        {
            moveTo(*by.player, *online);
            return yes("You're with " + name);
        }
        moveTo(*online, *by.player);
        systemChat(*online, by.name + " brought you here.");
        return yes("Brought " + name + " here");
    }
    if (cmd == "inspect")
    {
        askAudit(by.player ? by.player->clientId : 0, "Lately", {account, {}, 0, 10}); // its newest audit rows follow
        ModReply r = yes("Inspected " + name);
        r.lines = inspectLines(account);
        return r;
    }

    // role
    const std::string to = lower(args);
    const std::optional<Role> role = to == "player" ? std::optional(Role::Player) : to == "mod" ? std::optional(Role::Mod) :
        to == "admin"                                                                           ? std::optional(Role::Admin) :
                                                                                                  std::nullopt;
    if (!role) return no(use);
    if (by.player && holderOf(by.player->account) == holder) return no("You can't change your own role");
    if (*role == theirs) return no(std::format("{} already has the role {}", name, to));
    if (*role == Role::Player) m_roles.erase(holder);
    else m_roles[holder] = *role;
    if (m_io)
        m_io->post([r = persist::RoleRecord{holder, to, by.name, now}](persist::Database& db)
        { persist::store::saveRole(db, r); });
    for (Player* o : inWorld())
    {
        o->characterSent = false; // its flags tell the client which commands it has
        if (*role == Role::Player && o->gm)
        {
            o->gm = false;
            o->statsDirty = true;
        }
        systemChat(*o, *role == Role::Player ? "You're no longer a moderator." : std::format("You're now {} on this server. Type /help for your commands.", *role == Role::Admin ? "an admin" : "a moderator"));
    }
    return yes(std::format("{} now has the role {}", name, to));
}

bool GameServer::longBan(const persist::PunishmentRecord& ban) { return ban.until == 0 || ban.until - ban.at > kModBanSeconds; }

void GameServer::moveTo(Player& who, const Player& where)
{
    const glm::vec3 at = where.sim.state.position;
    if (who.realm == where.realm)
    {
        if (who.trade.partner) closeTrade(who, who.name + " left the area");
        cancelGather(who, {});
        debugTeleport(who.id, at);
        return;
    }
    if (realmOf(who).overworld()) who.returnPos = who.sim.state.position; // where leaving the dungeon puts them
    movePlayerToRealm(who, where.realm, at);
}

// What a character is and has, online or not, as chat lines.
std::vector<std::string> GameServer::inspectLines(const std::string& account)
{
    std::vector<std::string> out;
    const std::string name = displayNameOf(account), holder = holderOf(account);
    const Player* online = playerByName(account);
    std::optional<persist::CharacterRecord> rec;
    if (online) rec = recordOf(*online);
    else if (const auto it = m_characters.find(account); it != m_characters.end()) rec = it->second;
    else if (m_dbRead) rec = persist::store::loadCharacter(*m_dbRead, account);

    const auto login = m_lastAddress.find(holder);
    out.push_back(std::format("{}: {}, {}, account {}, address {}", name, nameOf(roleOf(holder)), online ? "online" : "offline",
        holder.starts_with("c:") ? std::string("key file") : holder, login == m_lastAddress.end() ? std::string("unknown") : login->second));
    const i64 now = unixNow();
    for (const auto* all : {&m_mutes, &m_bans})
        if (const auto it = all->find(holder); it != all->end() && it->second.active(now))
            out.push_back(std::format("{} {} by {}{}", all == &m_bans ? "Banned" : "Muted", untilText(it->second.until), it->second.by,
                it->second.reason.empty() ? "" : ": " + it->second.reason));
    if (!rec)
    {
        out.push_back("Never played.");
        return out;
    }
    const std::string& deepest = rec->spec.empty() ? rec->cls : rec->spec;
    const ClassDef* cls = m_content.combat.cls(deepest);
    out.push_back(std::format("Level {} {}, {} gold", rec->level, cls ? cls->name : deepest.empty() ? std::string("adventurer") :
                                                                                                      deepest,
        rec->gold));

    // Items by name, joined into lines short enough for chat.
    const auto items = [&](const std::string& title, int from, int to)
    {
        std::map<std::string, u64> held;
        for (const auto& [ref, content] : rec->inventory)
        {
            if (ref < from || ref >= to) continue;
            if (const auto* s = std::get_if<ItemStack>(&content)) held[m_content.items.displayName(s->item, s->variant)] += s->count;
            else if (const auto* g = std::get_if<GearInstance>(&content)) held[gearName(*g, m_content.items)] += 1;
        }
        std::string text = title + ": ";
        if (held.empty()) text += "nothing";
        bool any = false;
        for (const auto& [what, n] : held)
        {
            const std::string one = n > 1 ? std::format("{} x{}", what, n) : what;
            if (text.size() + one.size() + 2 > kMaxLine)
            {
                out.push_back(std::move(text));
                text = "   ";
                any = false;
            }
            text += (any ? ", " : "") + one;
            any = true;
        }
        out.push_back(std::move(text));
    };
    items("Worn", kEquipBase, kEquipBase + kEquipSlots);
    items("Bags", 0, kEquipBase);
    items("Bank", kBankBase, kBankBase + kBankSlots);
    size_t letters = 0, attached = 0;
    u64 gold = 0;
    for (const auto& [_, m] : m_mail)
        if (m.to == account)
        {
            ++letters;
            gold += m.gold;
            attached += m.items.size();
        }
    out.push_back(std::format("Mail: {} letter{}, holding {} gold and {} item{}", letters, letters == 1 ? "" : "s", gold, attached, attached == 1 ? "" : "s"));
    return out;
}

} // namespace bq::sim
