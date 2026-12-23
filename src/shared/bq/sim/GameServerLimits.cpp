// Stage 16 milestone 11: limits on what one player or address may do, and names nobody may take
// (docs/MODERATION.md#limits). A limit hit is logged, not punished. Connections per address are
// the ServerHost's (net/ServerHost.cpp).
#include "bq/sim/GameServer.h"

#include "bq/core/Log.h"
#include "bq/net/SocialMessages.h"

#include <algorithm>
#include <format>
#include <fstream>
#include <iterator>

namespace bq::sim
{
namespace
{
constexpr double kActionBurst = 2.0;       // seconds' worth: what a network hiccup may release at once
constexpr double kLogEvery = 60.0;         // a player over the limit is logged this often
constexpr u32 kAnswered = 60;              // dropped actions answered between those; the rest are silent
constexpr const char* kOwnNames = "blocked_names.txt"; // in the data folder
} // namespace

bool GameServer::actionAllowance(u32 clientId, net::MessageType type, std::span<const u8> data)
{
    // Movement and terrain come many a second, and have their own rules.
    if (m_cfg.actionsPerSecond == 0 || type == net::MessageType::InputBatch || type == net::MessageType::ChunkRequest) return true;
    const double rate = m_cfg.actionsPerSecond, most = rate * kActionBurst;
    if (m_actionBudgets.size() > 64 && m_actionBudgets.size() > 2 * m_host.peerCount())
        std::erase_if(m_actionBudgets, [&](const auto& kv)
        { return m_host.client(kv.first) == nullptr; });
    ActionBudget& b = m_actionBudgets[clientId];
    b.tokens = b.tokens < 0.0 ? most : std::min(most, b.tokens + (m_now - b.at) * rate);
    b.at = m_now;
    if (b.tokens >= 1.0)
    {
        b.tokens -= 1.0;
        return true;
    }

    const auto it = m_players.find(clientId);
    if (b.loggedAt < 0.0 || m_now - b.loggedAt >= kLogEvery)
    {
        BQ_LOG_WARN("server", "limit: {} sends more than {} actions a second{}", it != m_players.end() ? it->second.name : std::format("client {}", clientId), m_cfg.actionsPerSecond,
            b.dropped ? std::format(" ({} dropped)", b.dropped) : std::string());
        b.loggedAt = m_now;
        b.dropped = 0;
    }
    if (++b.dropped > kAnswered) return false;
    // Whoever waits for an answer gets one.
    std::optional<u32> request;
    if (type == net::MessageType::PlayerAction)
    {
        if (const auto a = net::decodePlayerAction(data)) request = a->requestId;
    }
    else if (type == net::MessageType::MailSend)
    {
        if (const auto a = net::decodeMailSend(data)) request = a->requestId;
    }
    else if (type == net::MessageType::ModCommand)
    {
        if (const auto a = net::decodeModCommand(data)) request = a->requestId;
    }
    if (it != m_players.end())
    {
        if (request) m_host.send(clientId, net::Channel::Control, net::encode(net::ActionResult{*request, false, kSlowDown}), true);
    }
    else if (m_lobby.contains(clientId))
    {
        net::CharacterActionResult r;
        r.ok = false;
        r.message = kSlowDown;
        r.reason = net::DisconnectReason::TooManyRequests;
        m_host.send(clientId, net::Channel::Control, net::encode(r), true);
    }
    return false;
}

bool GameServer::loginBlocked(const std::string& address)
{
    std::erase_if(m_loginBlocks, [&](const auto& kv)
    { return m_now >= kv.second; });
    return m_loginBlocks.contains(address);
}

// A token the Master Server didn't accept. Guessing one, or a broken client asking for ever, costs
// the Master Server a request each time.
void GameServer::loginFailed(const std::string& address)
{
    if (m_cfg.badLogins == 0 || (net::isLoopback(address) && !m_cfg.host.limitLoopback)) return;
    m_badLogins.add(address, m_now);
    if (!m_badLogins.full(address, m_now)) return;
    m_badLogins.clear(address);
    m_loginBlocks[address] = m_now + m_cfg.loginBlockSeconds;
    BQ_LOG_WARN("server", "limit: {} failed to sign in {} times, no logins from it for {:.0f} s", address, m_cfg.badLogins, m_cfg.loginBlockSeconds);
}

void GameServer::loadNameRules()
{
    m_names = m_content.names;
    if (m_cfg.dataDir.empty()) return;
    std::ifstream f(m_cfg.dataDir / kOwnNames, std::ios::binary);
    if (!f) return;
    const size_t before = m_names.blockedCount();
    m_names.addBlocked(std::string(std::istreambuf_iterator<char>(f), {}));
    BQ_LOG_INFO("server", "{}: {} more blocked word(s)", kOwnNames, m_names.blockedCount() - before);
}

std::optional<std::string> GameServer::newNameProblem(const std::string& name) const
{
    if (m_names.reserved(name)) return std::format("The name {} is kept for the server's people. Choose another.", name);
    if (m_names.blocked(name)) return "That name isn't allowed here. Choose another.";
    return std::nullopt;
}

} // namespace bq::sim
