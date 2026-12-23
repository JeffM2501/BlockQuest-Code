// Stage 16 milestone 10: what only the server's own console can do (docs/MODERATION.md#the-server-console),
// and the shutdown that counts down to the players.
#include "bq/sim/GameServer.h"

#include "bq/core/Log.h"
#include "bq/net/ItemMessages.h"
#include "bq/net/SocialMessages.h"
#include "bq/persist/IoThread.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>

namespace bq::sim
{
namespace
{

constexpr int kMaxShutdownMinutes = 24 * 60;
constexpr double kShutdownNow = 10.0; // `shutdown` without minutes: seconds of warning
constexpr std::array<double, 4> kShutdownMarks{600.0, 300.0, 60.0, 10.0}; // told again with this many seconds left

std::string leftText(double seconds)
{
    const int s = static_cast<int>(std::ceil(seconds));
    if (s < 60) return std::format("{} second{}", s, s == 1 ? "" : "s");
    const int m = (s + 59) / 60;
    return std::format("{} minute{}", m, m == 1 ? "" : "s");
}

} // namespace

void GameServer::announceAll(const std::string& text)
{
    for (auto& [_, o] : m_players)
    {
        m_host.send(o.clientId, net::Channel::Control, net::encode(net::ServerMessage{text, true}), true);
        systemChat(o, "[Announcement] " + text);
    }
}

GameServer::ModReply GameServer::runServerCommand(std::string_view line)
{
    if (const size_t start = line.find_first_not_of(' '); start != std::string_view::npos) line.remove_prefix(start);
    if (line.starts_with('/')) line.remove_prefix(1); // as typed in game
    ModReply r = runModCommand({"the server", Role::Server, nullptr}, line);
    if (!r.ok && r.message.starts_with("Use: /")) r.message.erase(5, 1); // the console needs none
    return r;
}

std::vector<std::string> GameServer::consoleHelp()
{
    return {"players                          who is on: level, account, address, how long",
        "save                             write every character and the world now",
        "shutdown [minutes]               count down to the players, save and stop (without minutes: 10 seconds)",
        "shutdown now | shutdown cancel   stop at once | call it off",
        "announce text",
        "kick name [reason]",
        "mute name minutes [reason]       unmute name",
        "ban name days|perm [reason]      unban name",
        "inspect name",
        "audit name [kind] [days]",
        "role name player|mod|admin",
        "restore name                     bring back a deleted character (level 10 or more, for 30 days)",
        "reload                           run the gameplay scripts again"};
}

std::vector<std::string> GameServer::playerLines() const
{
    std::vector<const Player*> on;
    for (const auto& [_, p] : m_players) on.push_back(&p);
    std::sort(on.begin(), on.end(), [](const Player* a, const Player* b)
    { return a->name < b->name; });
    std::vector<std::string> out;
    for (const Player* p : on)
    {
        const std::string holder = holderOf(p->account);
        const Role role = roleOf(holder);
        out.push_back(std::format("{}: level {}{}, account {}, address {}, {} min", p->name, p->level, role == Role::Admin ? ", admin" : role == Role::Mod ? ", mod" :
                                                                                                                                                             "",
            holder.starts_with("c:") ? std::string("key file") : holder, p->address, static_cast<int>((m_now - p->joinedAt) / 60.0)));
    }
    return out;
}

GameServer::ModReply GameServer::saveNow()
{
    if (!m_io) return {false, "This server saves nothing", {}};
    flushCharacters(true);
    flushWorld();
    m_io->post([](persist::Database&)
    { BQ_LOG_INFO("console", "Saved"); }); // after the jobs above
    return {true, std::format("Saving the world and {} player{}", m_players.size(), m_players.size() == 1 ? "" : "s"), {}};
}

GameServer::ModReply GameServer::planShutdown(std::string_view arg)
{
    if (arg == "cancel")
    {
        if (m_stopAt < 0.0) return {false, "No shutdown is planned", {}};
        m_stopAt = -1.0;
        announceAll("The shutdown is called off.");
        return {true, "The shutdown is called off", {}};
    }
    double wait = kShutdownNow;
    if (arg == "now") wait = 0.0;
    else if (!arg.empty())
    {
        int minutes = 0;
        const auto [end, err] = std::from_chars(arg.data(), arg.data() + arg.size(), minutes);
        if (err != std::errc{} || end != arg.data() + arg.size() || minutes < 1 || minutes > kMaxShutdownMinutes)
            return {false, std::format("Use: shutdown [minutes, 1-{}], shutdown now or shutdown cancel", kMaxShutdownMinutes), {}};
        wait = minutes * 60.0;
    }
    m_stopAt = m_now + wait; // a new time replaces the old one
    m_stopTold = wait;
    if (wait <= 0.0) return {true, "Shutting down now", {}};
    announceAll(std::format("The server shuts down in {}.", leftText(wait)));
    return {true, std::format("Shutting down in {}", leftText(wait)), {}};
}

// Tells the players at each mark. shutdownDue() then ends the server program's loop, which saves.
void GameServer::tickShutdown()
{
    if (m_stopAt < 0.0) return;
    const double left = m_stopAt - m_now;
    double mark = 0.0; // the smallest one passed since the last word
    for (const double m : kShutdownMarks)
        if (m < m_stopTold && left <= m) mark = m;
    if (mark <= 0.0 || left <= 0.0) return;
    m_stopTold = mark;
    announceAll(std::format("The server shuts down in {}.", leftText(mark)));
    BQ_LOG_INFO("console", "Shutting down in {}", leftText(mark));
}

void GameServer::tellShutdown(Player& p)
{
    if (m_stopAt >= 0.0) systemChat(p, std::format("[Announcement] The server shuts down in {}.", leftText(std::max(1.0, m_stopAt - m_now))));
}

} // namespace bq::sim
