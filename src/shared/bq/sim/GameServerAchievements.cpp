// GameServer: achievements and titles (Stage 15 milestone 11; docs/ACHIEVEMENTS.md). The systems
// that do things report them here (achieve: a kill, a dungeon cleared, a quest, a catch, a
// gather, a craft); stat achievements (level, a skill's level, towns, explored map) are checked
// once a second. Completing one says so to the player and their party, emits
// OnAchievementEarned and may unlock a title, worn with SetTitle and shown under the name. The
// client gets every achievement with progress at join and the changed ones after
// (AchievementState); character_achievements and characters.title save them.
#include "bq/sim/GameServer.h"

#include "bq/core/Log.h"

#include <algorithm>
#include <ctime>
#include <format>

#include <sol/sol.hpp>

namespace bq::sim
{

namespace
{
constexpr double kStatCheckEvery = 1.0; // seconds between stat achievement checks per player
}

std::pair<u32, i64> GameServer::achievementOf(net::NetId player, std::string_view id) const
{
    for (const auto& [_, p] : m_players)
        if (p.id == player)
        {
            auto it = p.achievements.find(id);
            return it == p.achievements.end() ? std::pair<u32, i64>{0, 0} : std::pair<u32, i64>{it->second.progress, it->second.completed};
        }
    return {0, 0};
}

std::string GameServer::titleOf(net::NetId player) const
{
    for (const auto& [_, p] : m_players)
        if (p.id == player) return p.title;
    return {};
}

void GameServer::achieve(Player& p, std::string_view kind, std::string_view subject, const std::vector<std::string>& tags, u32 n)
{
    if (n == 0) return;
    for (const auto& d : m_content.achievements.all())
    {
        if (d.kind != kind || !AchievementDatabase::matches(d, subject, tags)) continue;
        auto& a = p.achievements[d.id];
        if (a.completed) continue;
        a.progress = static_cast<u32>(std::min<u64>(static_cast<u64>(a.progress) + n, d.n));
        p.achievementsChanged.push_back(d.id);
        p.saveDirty = true;
        if (a.progress >= d.n) completeAchievement(p, d);
    }
}

void GameServer::achieveAll(const std::vector<Player*>& players, std::string_view kind, std::string_view subject, const std::vector<std::string>& tags)
{
    for (Player* p : players)
        if (p) achieve(*p, kind, subject, tags);
}

void GameServer::checkStatAchievements(Player& p)
{
    for (const auto& d : m_content.achievements.all())
    {
        if (!d.stat()) continue;
        u64 value = 0;
        if (d.kind == "level") value = static_cast<u64>(std::max(0, p.level));
        else if (d.kind == "skill") value = static_cast<u64>(std::max(0, p.skills.set.level(m_content.skills, d.of.front())));
        else if (d.kind == "towns") value = p.map.explored.towns().size();
        else if (d.kind == "explore") value = p.map.explored.cellCount();
        const u32 v = static_cast<u32>(std::min<u64>(value, d.n));
        auto it = p.achievements.find(d.id);
        if (v == 0 && it == p.achievements.end()) continue;
        auto& a = it == p.achievements.end() ? p.achievements[d.id] : it->second;
        if (a.completed || v <= a.progress) continue; // progress never goes back (a respec, a lost skill)
        a.progress = v;
        p.achievementsChanged.push_back(d.id);
        p.saveDirty = true;
        if (a.progress >= d.n) completeAchievement(p, d);
    }
}

void GameServer::completeAchievement(Player& p, const AchievementDef& d)
{
    auto& a = p.achievements[d.id];
    if (a.completed) return;
    a.progress = d.n;
    a.completed = static_cast<i64>(std::time(nullptr));
    p.achievementsChanged.push_back(d.id);
    p.saveDirty = true;
    message(p, std::format("Achievement: {} (+{} points)", d.name, d.points));
    if (!d.title.empty()) systemChat(p, std::format("You earned the title \"{}\". Wear it from the Achievements tab ({{key:character}}).", d.title));
    if (const Party* party = partyOf(p))
        for (auto& [_, o] : m_players)
            if (o.id != p.id && std::find(party->members.begin(), party->members.end(), o.account) != party->members.end())
                systemChat(o, std::format("{} earned the achievement [{}]", p.name, d.name));
    m_events.emit(GameEvent::OnAchievementEarned, {{"player", static_cast<double>(p.id)}, {"achievement", d.id}, {"points", static_cast<double>(d.points)}});
    BQ_LOG_INFO("server", "{} earned achievement {}", p.name, d.id);
}

net::ActionResult GameServer::setTitle(Player& p, const net::PlayerAction& a)
{
    const std::string title = a.strAt(0);
    if (!title.empty())
    {
        const AchievementDef* d = m_content.achievements.byTitle(title);
        auto it = d ? p.achievements.find(d->id) : p.achievements.end();
        if (it == p.achievements.end() || !it->second.completed) return {a.requestId, false, "You haven't earned that title"};
    }
    if (title != p.title)
    {
        p.title = title;
        p.titleChanged = true;
        p.statsDirty = true; // the appearance (nameplate) carries it
        p.saveDirty = true;
    }
    return {a.requestId, true, {}};
}

// ---- scripting (Stage 15 milestone 12) ---------------------------------------------------------

void GameServer::bindAchievementApi()
{
    sol::state& lua = m_scripts->lua();
    sol::table bq = lua["bq"];
    sol::table ach = lua.create_table();
    bq["achievement"] = ach;
    // Every function takes a player's entity id and an achievement id. An unknown achievement is an
    // error (a typo); an unknown player is not (they may have left).
    auto defOf = [this](const char* fn, const std::string& id) -> const AchievementDef&
    {
        const AchievementDef* d = m_content.achievements.find(id);
        if (!d) throw sol::error(std::string("bq.achievement.") + fn + ": unknown achievement '" + id + "'");
        return *d;
    };
    // bq.achievement.give(player, id) -> true if it was completed now (false: done already, or no player).
    ach.set_function("give", [this, defOf](double player, const std::string& id)
    {
        const AchievementDef& d = defOf("give", id);
        Player* p = playerByEntity(static_cast<net::NetId>(player));
        if (!p) return false;
        if (auto it = p->achievements.find(d.id); it != p->achievements.end() && it->second.completed) return false;
        completeAchievement(*p, d);
        return true;
    });
    // bq.achievement.add(player, id [, n = 1]) -> the progress after. Only "script" achievements:
    // the server counts the other kinds itself.
    ach.set_function("add", [this, defOf](double player, const std::string& id, sol::optional<double> n) -> double
    {
        const AchievementDef& d = defOf("add", id);
        if (d.kind != "script") throw sol::error("bq.achievement.add: '" + d.id + "' is a " + d.kind + " achievement: only script achievements are added to");
        const double by = n.value_or(1.0);
        if (!(by >= 1.0 && by <= 1000000.0)) throw sol::error("bq.achievement.add: n must be 1..1000000");
        Player* p = playerByEntity(static_cast<net::NetId>(player));
        if (!p) return 0.0;
        auto& a = p->achievements[d.id];
        if (!a.completed)
        {
            a.progress = static_cast<u32>(std::min<u64>(static_cast<u64>(a.progress) + static_cast<u64>(by), d.n));
            p->achievementsChanged.push_back(d.id);
            p->saveDirty = true;
            if (a.progress >= d.n) completeAchievement(*p, d);
        }
        return static_cast<double>(p->achievements[d.id].progress);
    });
    // bq.achievement.get(player, id) -> {progress, n, done, completed (unix seconds, 0 = not yet)} or nil.
    ach.set_function("get", [this, defOf](sol::this_state s, double player, const std::string& id) -> sol::object
    {
        const AchievementDef& d = defOf("get", id);
        sol::state_view L(s);
        const Player* p = playerByEntity(static_cast<net::NetId>(player));
        if (!p) return sol::make_object(L, sol::lua_nil);
        sol::table t = L.create_table();
        auto it = p->achievements.find(d.id);
        t["progress"] = it == p->achievements.end() ? 0.0 : static_cast<double>(it->second.progress);
        t["n"] = static_cast<double>(d.n);
        t["completed"] = it == p->achievements.end() ? 0.0 : static_cast<double>(it->second.completed);
        t["done"] = it != p->achievements.end() && it->second.completed > 0;
        return t;
    });
    // bq.achievement.points(player) -> the points of everything they've done (0 for no player).
    ach.set_function("points", [this](double player) -> double
    {
        const Player* p = playerByEntity(static_cast<net::NetId>(player));
        if (!p) return 0.0;
        double sum = 0.0;
        for (const auto& [id, a] : p->achievements)
            if (a.completed)
                if (const AchievementDef* d = m_content.achievements.find(id)) sum += d->points;
        return sum;
    });
    // bq.achievement.title(player) -> the title they wear ("" for none or no player).
    ach.set_function("title", [this](double player) -> std::string
    {
        const Player* p = playerByEntity(static_cast<net::NetId>(player));
        return p ? p->title : std::string();
    });
}

void GameServer::tickAchievements(double now)
{
    if (m_content.achievements.empty()) return;
    for (auto& [_, p] : m_players)
    {
        if (now >= p.achievementStatsAt)
        {
            p.achievementStatsAt = now + kStatCheckEvery;
            checkStatAchievements(p);
        }
        if (p.achievementsSent && p.achievementsChanged.empty() && !p.titleChanged) continue;
        net::AchievementState m;
        m.full = !p.achievementsSent;
        m.title = p.title;
        auto entry = [&](const std::string& id)
        {
            auto it = p.achievements.find(id);
            if (it == p.achievements.end()) return;
            m.entries.push_back({id, it->second.progress, it->second.completed});
        };
        if (m.full)
            for (const auto& [id, _a] : p.achievements) entry(id);
        else
        {
            std::sort(p.achievementsChanged.begin(), p.achievementsChanged.end());
            p.achievementsChanged.erase(std::unique(p.achievementsChanged.begin(), p.achievementsChanged.end()), p.achievementsChanged.end());
            for (const auto& id : p.achievementsChanged) entry(id);
        }
        if (m.entries.size() > net::kMaxAchievementEntries) m.entries.resize(net::kMaxAchievementEntries);
        m_host.send(p.clientId, net::Channel::Control, net::encode(m), true);
        p.achievementsSent = true;
        p.achievementsChanged.clear();
        p.titleChanged = false;
    }
}

} // namespace bq::sim
