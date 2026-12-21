#include "bq/skills/Fishing.h"

#include "bq/vfs/Vfs.h"

#include <nlohmann/json.hpp>

#include <algorithm>

namespace bq
{

bool FishingDatabase::load(const vfs::Vfs& vfs, std::string* error)
{
    *this = {};
    for (const auto& path : vfs.list("assets:/data/fishing"))
    {
        if (!path.ends_with(".json")) continue;
        const auto text = vfs.readText(path);
        if (!text || !parse(*text, path, error)) return false;
    }
    return true;
}

bool FishingDatabase::parse(std::string_view json, std::string_view file, std::string* error)
{
    auto fail = [&](std::string msg)
    {
        if (error) *error = std::string(file) + ": " + std::move(msg);
        return false;
    };
    const auto j = nlohmann::json::parse(json, nullptr, false);
    if (!j.is_object()) return fail("not a JSON object");
    if (auto c = j.find("config"); c != j.end() && c->is_object())
    {
        FishingConfig& k = m_config;
        k.range = c->value("range", k.range);
        k.biteMin = c->value("bite_min", k.biteMin);
        k.biteMax = c->value("bite_max", k.biteMax);
        k.hookWindow = c->value("hook_window", k.hookWindow);
        k.pullSeconds = c->value("pull_seconds", k.pullSeconds);
        k.strainRate = c->value("strain_rate", k.strainRate);
        k.easeRate = c->value("ease_rate", k.easeRate);
        k.slipRate = c->value("slip_rate", k.slipRate);
        k.reelTimeout = c->value("reel_timeout", k.reelTimeout);
        k.moveTolerance = c->value("move_tolerance", k.moveTolerance);
        if (k.range < 2.0f || k.range > 32.0f || k.biteMin < 0.5 || k.biteMax < k.biteMin || k.hookWindow < 0.2 || k.pullSeconds < 0.5 ||
            k.strainRate <= 0.0 || k.easeRate <= 0.0 || k.slipRate < 0.0 || k.reelTimeout < k.pullSeconds || k.moveTolerance < 0.1f)
            return fail("config: range 2..32, 0.5 <= bite_min <= bite_max, hook_window >= 0.2, pull_seconds >= 0.5, strain_rate and ease_rate > 0, "
                        "slip_rate >= 0, reel_timeout >= pull_seconds, move_tolerance >= 0.1");
    }
    for (const auto& t : j.value("tables", nlohmann::json::array()))
    {
        FishTable ft;
        ft.id = t.value("id", std::string());
        for (const auto& b : t.value("biomes", nlohmann::json::array())) ft.biomes.push_back(b.get<std::string>());
        ft.minDepth = t.value("min_depth", ft.minDepth);
        ft.maxDepth = t.value("max_depth", ft.maxDepth);
        const std::string what = "table '" + ft.id + "': ";
        if (ft.id.empty() || ft.biomes.empty() || ft.minDepth < 1 || ft.maxDepth < ft.minDepth) return fail(what + "needs an id, biomes and 1 <= min_depth <= max_depth");
        if (std::any_of(m_tables.begin(), m_tables.end(), [&](const FishTable& o)
        { return o.id == ft.id; }))
            return fail(what + "defined twice");
        for (const auto& c : t.value("catches", nlohmann::json::array()))
        {
            FishCatch fc;
            fc.item = c.value("item", std::string());
            fc.weight = c.value("weight", fc.weight);
            fc.skill = c.value("skill", fc.skill);
            fc.xp = c.value("xp", fc.xp);
            fc.strength = c.value("strength", fc.strength);
            fc.rumor = c.value("rumor", false);
            fc.rare = c.value("rare", false);
            if ((fc.item.empty() && !fc.rumor) || fc.weight == 0 || fc.skill < 1 || fc.strength < 0.3f || fc.strength > 3.0f)
                return fail(what + "a catch needs an item (or rumor), weight >= 1, skill >= 1 and strength 0.3..3");
            ft.catches.push_back(std::move(fc));
        }
        if (ft.catches.empty()) return fail(what + "no catches");
        if (std::none_of(ft.catches.begin(), ft.catches.end(), [](const FishCatch& c)
        { return c.skill <= 1; }))
            return fail(what + "nothing a level 1 angler can catch");
        m_tables.push_back(std::move(ft));
    }
    return true;
}

const FishTable* FishingDatabase::table(std::string_view biome, int depth) const
{
    for (const auto& t : m_tables)
        if (depth >= t.minDepth && depth <= t.maxDepth && std::find(t.biomes.begin(), t.biomes.end(), biome) != t.biomes.end()) return &t;
    return nullptr;
}

} // namespace bq
