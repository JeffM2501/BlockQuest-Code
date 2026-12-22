// Stage 16 milestone 2: Master Server logins (docs/stages/STAGE_16.md, docs/PERSISTENCE.md#accounts).
// With AuthMode::Master the host holds each hello until the Master Server says its session
// token is good; the token's player then owns the characters it plays.
#include "bq/sim/GameServer.h"

#include "bq/core/Log.h"
#include "bq/net/MasterClient.h"
#include "bq/persist/IoThread.h"

#include <algorithm>
#include <ctime>
#include <format>

namespace bq::sim
{

bool GameServer::holdForLogin(const net::ConnectedClient& c)
{
    if (m_cfg.auth != AuthMode::Master) return false;
    PendingLogin pl;
    pl.since = m_now;
    if (!c.hello.sessionToken.empty() && m_cfg.master) pl.request = m_cfg.master->validateTokenAsync(c.hello.sessionToken);
    m_pendingLogins[c.clientId] = pl;
    return true;
}

void GameServer::pumpLogins(u64 tick)
{
    if (m_pendingLogins.empty()) return;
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
            if (!m_cfg.master) refuse(it->first, DisconnectReason::AuthFailed, "This server's login service isn't set up.");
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
                if (r.reason == "expired") refuse(clientId, DisconnectReason::TokenExpired, "Your sign-in has expired. Sign in again.");
                else if (r.reason == "banned") refuse(clientId, DisconnectReason::AuthFailed, "This account can't sign in.");
                else refuse(clientId, DisconnectReason::AuthFailed, "Your sign-in wasn't accepted. Sign in again.");
                continue;
            }
            m_logins[clientId] = LoginIdentity{r.playerId, r.displayName};
            if (m_io)
                m_io->post([id = r.playerId, name = r.displayName](persist::Database& db)
                { persist::store::upsertPlayerAccount(db, id, name); });
            BQ_LOG_INFO("server", "client {} signed in as Master Server player {} ({})", clientId, r.playerId, r.displayName);
            m_host.admit(clientId, tick);
            // Turned away after all (the name, the character limit): forget the login.
            if (const auto* after = m_host.client(clientId); !after || !after->active) m_logins.erase(clientId);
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

// A checked login's character: its own, or a new one while it has room.
std::optional<net::ServerHost::Refusal> GameServer::validateMasterLogin(const net::ConnectedClient& c, const std::string& key)
{
    using net::DisconnectReason;
    using Refusal = net::ServerHost::Refusal;
    const auto login = m_logins.find(c.clientId);
    if (login == m_logins.end()) return Refusal{DisconnectReason::AuthFailed, "Sign in through the Master Server first."};
    const std::string& player = login->second.playerId;
    auto it = m_accounts.find(key);
    // Another player's, or a key file's (claiming one comes in milestone 7).
    if (it != m_accounts.end() && it->second.ownerPlayerId != player)
        return Refusal{DisconnectReason::NameTaken, std::format("The name {} belongs to another player", c.name)};
    for (const auto& [_, p] : m_players)
        if (p.account == key) return Refusal{DisconnectReason::AlreadyOnline, std::format("{} is already in the world", c.name)};
    if (it != m_accounts.end()) return std::nullopt;

    const auto owned = std::count_if(m_accounts.begin(), m_accounts.end(), [&](const auto& kv)
    { return kv.second.ownerPlayerId == player; });
    if (owned >= static_cast<std::ptrdiff_t>(m_cfg.maxCharacters))
        return Refusal{DisconnectReason::CharacterLimit,
            std::format("You have {} characters on this server, the most it allows.", owned)};
    persist::AccountRecord a{key, c.name, {}, {}, static_cast<i64>(std::time(nullptr)), 0, player};
    m_accounts[key] = a;
    if (m_io)
        m_io->post([a](persist::Database& db)
        { persist::store::upsertAccount(db, a); });
    BQ_LOG_INFO("server", "{}: new character for Master Server player {} ({} of {})", c.name, player, owned + 1, m_cfg.maxCharacters);
    return std::nullopt;
}

} // namespace bq::sim
