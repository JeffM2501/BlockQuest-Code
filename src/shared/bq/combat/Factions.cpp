#include "bq/combat/Factions.h"

#include "bq/vfs/Vfs.h"

#include <nlohmann/json.hpp>

#include <algorithm>

namespace bq
{

const char* factionAttitudeName(FactionAttitude a)
{
    return a == FactionAttitude::Hostile ? "hostile" : "neutral";
}

bool FactionDatabase::load(const vfs::Vfs& vfs, std::string* error)
{
    const auto text = vfs.readText("assets:/data/factions/factions.json");
    if (!text)
    {
        *this = {};
        return true;
    }
    return parse(*text, error);
}

bool FactionDatabase::parse(std::string_view json, std::string* error)
{
    auto fail = [&](std::string msg)
    {
        if (error) *error = "factions.json: " + std::move(msg);
        return false;
    };
    const auto j = nlohmann::json::parse(json, nullptr, false);
    if (!j.is_object() || !j.contains("factions") || !j["factions"].is_array()) return fail("needs a \"factions\" array");
    FactionDatabase db;
    try
    {
        // Standing tiers (milestone 2): defaults are the stage's decision.
        const auto s = j.value("standing", nlohmann::json::object());
        db.m_minStanding = s.value("min", -3000);
        db.m_maxStanding = s.value("max", 3000);
        if (db.m_minStanding >= 0 || db.m_maxStanding <= 0 || db.m_minStanding < -1000000 || db.m_maxStanding > 1000000)
            return fail("standing: min must be below 0 and max above 0 (within a million)");
        db.m_tiers.clear();
        if (s.contains("tiers"))
            for (const auto& t : s["tiers"])
                db.m_tiers.push_back({t.at("id").get<std::string>(), t.value("name", t.at("id").get<std::string>()), t.at("from").get<i32>(),
                    t.value("discount", 0.0), t.value("service", true)});
        else
        {
            db.m_tiers = defaultTiers();
            db.m_tiers.front().from = db.m_minStanding;
        }
        if (db.m_tiers.empty() || db.m_tiers.front().from != db.m_minStanding) return fail("standing: the first tier must start at min");
        for (size_t i = 0; i < db.m_tiers.size(); ++i)
        {
            if (db.m_tiers[i].id.empty()) return fail("standing: a tier has no id");
            if (i > 0 && db.m_tiers[i].from <= db.m_tiers[i - 1].from) return fail("standing: tiers must start higher than the one before");
            if (db.m_tiers[i].from > db.m_maxStanding) return fail("standing: tier " + db.m_tiers[i].id + " starts above max");
            if (!(db.m_tiers[i].discount >= 0.0 && db.m_tiers[i].discount <= 0.5)) return fail("standing: tier " + db.m_tiers[i].id + ": discount must be 0..0.5");
            for (size_t k = 0; k < i; ++k)
                if (db.m_tiers[k].id == db.m_tiers[i].id) return fail("standing: tier " + db.m_tiers[i].id + " is listed twice");
        }
        for (const auto& f : j["factions"])
        {
            FactionDef d;
            d.id = f.at("id").get<std::string>();
            if (d.id.empty()) return fail("a faction has no id");
            if (db.find(d.id)) return fail("faction " + d.id + " is listed twice");
            d.name = f.value("name", d.id);
            d.description = f.value("description", std::string());
            const std::string players = f.value("players", std::string("neutral"));
            if (players == "hostile") d.players = FactionAttitude::Hostile;
            else if (players != "neutral") return fail("faction " + d.id + ": players must be \"neutral\" or \"hostile\"");
            if (f.contains("enemies")) d.enemies = f["enemies"].get<std::vector<std::string>>();
            d.reputation = f.value("reputation", true);
            if (f.contains("kill_reputation")) d.killReputation = f["kill_reputation"].get<std::map<std::string, i32>>();
            if (f.contains("guild"))
            {
                const auto& g = f["guild"];
                FactionDef::Guild guild;
                guild.where = g.value("where", std::string());
                if (g.contains("halls")) guild.halls = g["halls"].get<std::vector<std::string>>();
                if (!d.reputation) return fail("faction " + d.id + ": a guild needs reputation (standing is its membership)");
                if (guild.where.empty() || guild.where.size() > 400) return fail("faction " + d.id + ": guild.where must be 1..400 characters");
                if (guild.halls.size() > 16) return fail("faction " + d.id + ": guild.halls lists more than 16");
                for (size_t i = 0; i < guild.halls.size(); ++i)
                {
                    if (guild.halls[i].empty()) return fail("faction " + d.id + ": guild.halls has an empty id");
                    for (size_t k = 0; k < i; ++k)
                        if (guild.halls[k] == guild.halls[i]) return fail("faction " + d.id + ": guild.halls lists " + guild.halls[i] + " twice");
                }
                d.guild = std::move(guild);
            }
            db.m_factions.push_back(std::move(d));
            if (db.m_factions.size() > kMaxFactions) return fail("more than 256 factions");
        }
    }
    catch (const std::exception& e)
    {
        return fail(e.what());
    }
    const size_t n = db.m_factions.size();
    db.m_matrix.assign(n * n, false);
    for (size_t a = 0; a < n; ++a)
        for (const auto& e : db.m_factions[a].enemies)
        {
            const Index b = db.index(e);
            if (b == kNone) return fail("faction " + db.m_factions[a].id + ": enemy '" + e + "' is no faction");
            if (b - 1u == a) return fail("faction " + e + " can't be its own enemy");
            db.m_matrix[a * n + (b - 1u)] = true;
            db.m_matrix[(b - 1u) * n + a] = true;
        }
    for (const auto& f : db.m_factions)
        for (const auto& [target, delta] : f.killReputation)
        {
            const FactionDef* t = db.find(target);
            if (!t) return fail("faction " + f.id + ": kill_reputation names '" + target + "', no faction");
            if (!t->reputation) return fail("faction " + f.id + ": kill_reputation names " + target + ", which has no reputation");
            if (delta == 0 || delta < -10000 || delta > 10000) return fail("faction " + f.id + ": kill_reputation for " + target + " must be -10000..10000 and not 0");
        }
    *this = std::move(db);
    return true;
}

const FactionDef* FactionDatabase::find(std::string_view id) const
{
    for (const auto& f : m_factions)
        if (f.id == id) return &f;
    return nullptr;
}

FactionDatabase::Index FactionDatabase::index(std::string_view id) const
{
    for (size_t i = 0; i < m_factions.size(); ++i)
        if (m_factions[i].id == id) return static_cast<Index>(i + 1);
    return kNone;
}

bool FactionDatabase::enemies(Index a, Index b) const
{
    const size_t n = m_factions.size();
    if (a == kNone || b == kNone || a > n || b > n) return false;
    return m_matrix[(a - 1u) * n + (b - 1u)];
}

std::vector<StandingTier> FactionDatabase::defaultTiers()
{
    return {{"hostile", "Hostile", -3000, 0.0, false}, {"neutral", "Neutral", -1000}, {"friendly", "Friendly", 500, 0.05}, {"honored", "Honored", 1500, 0.10},
        {"exalted", "Exalted", 2500, 0.15}};
}

i32 FactionDatabase::clampStanding(i64 v) const
{
    return static_cast<i32>(std::clamp<i64>(v, m_minStanding, m_maxStanding));
}

size_t FactionDatabase::tierOf(i32 standing) const
{
    size_t best = 0;
    for (size_t i = 0; i < m_tiers.size(); ++i)
        if (standing >= m_tiers[i].from) best = i;
    return best;
}

int FactionDatabase::tierIndex(std::string_view id) const
{
    for (size_t i = 0; i < m_tiers.size(); ++i)
        if (m_tiers[i].id == id) return static_cast<int>(i);
    return -1;
}

bool FactionDatabase::reaches(i32 standing, std::string_view tierId) const
{
    const int t = tierIndex(tierId);
    return t >= 0 && standing >= m_tiers[static_cast<size_t>(t)].from;
}

std::vector<const FactionDef*> FactionDatabase::guilds() const
{
    std::vector<const FactionDef*> out;
    for (const auto& f : m_factions)
        if (f.guild) out.push_back(&f);
    return out;
}

std::vector<const FactionDef*> FactionDatabase::tracked() const
{
    std::vector<const FactionDef*> out;
    for (const auto& f : m_factions)
        if (f.reputation) out.push_back(&f);
    return out;
}

bool FactionDatabase::hostileToPlayers(Index f) const
{
    const FactionDef* d = at(f);
    return d && d->players == FactionAttitude::Hostile;
}

} // namespace bq
