#include "bq/schema/Definitions.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <set>

namespace bq
{

std::string resolveFaceTextures(const std::vector<std::pair<std::string, std::string>>& keys,
    std::array<std::string, kTextureFaces>& out)
{
    out = {};
    // Least to most specific; each level overrides the previous.
    static const std::pair<const char*, std::vector<int>> levels[] = {
        {"all", {0, 1, 2, 3, 4, 5, 6, 7}},
        {"sides", {0, 1, 4, 5, 7}},
        {"top", {2, 6}}, // the slope defaults to the top texture
        {"bottom", {3}},
        {"east", {0}},
        {"west", {1}},
        {"south", {4}},
        {"north", {5}},
        {"slope", {6}},
    };
    for (const auto& [k, _] : keys)
    {
        bool known = false;
        for (const auto& [name, faces] : levels) known |= k == name;
        if (!known) return "unknown textures key '" + k + "' (all, sides, top, bottom, north, south, east, west, slope)";
    }
    for (const auto& [name, faces] : levels)
        for (const auto& [k, v] : keys)
            if (k == name)
                for (int f : faces) out[static_cast<size_t>(f)] = v;
    return {};
}

std::optional<u32> parseColor(std::string_view s)
{
    if (s.size() != 7 && s.size() != 9) return std::nullopt;
    if (s[0] != '#') return std::nullopt;
    u32 v = 0;
    for (size_t i = 1; i < s.size(); ++i)
    {
        const char c = s[i];
        u32 d;
        if (c >= '0' && c <= '9') d = static_cast<u32>(c - '0');
        else if (c >= 'a' && c <= 'f') d = static_cast<u32>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = static_cast<u32>(c - 'A' + 10);
        else return std::nullopt;
        v = (v << 4) | d;
    }
    if (s.size() == 7) v = (v << 8) | 0xFFu;
    return v;
}

std::optional<EquipSlot> equipSlotFromString(std::string_view s)
{
    if (s == "none") return EquipSlot::None;
    if (s == "weapon") return EquipSlot::Weapon;
    if (s == "offhand") return EquipSlot::Offhand;
    if (s == "helm") return EquipSlot::Helm;
    if (s == "chest") return EquipSlot::Chest;
    if (s == "legs") return EquipSlot::Legs;
    if (s == "boots") return EquipSlot::Boots;
    if (s == "ring") return EquipSlot::Ring;
    if (s == "amulet") return EquipSlot::Amulet;
    return std::nullopt;
}

std::optional<GameConfig> parseGameConfig(std::string_view jsonText, std::string* error)
{
    auto j = nlohmann::json::parse(jsonText, nullptr, false);
    if (j.is_discarded() || !j.is_object())
    {
        if (error) *error = "game.json: invalid JSON";
        return std::nullopt;
    }
    GameConfig c;
    c.name = j.value("name", c.name);
    c.protocolVersion = j.value("protocol_version", c.protocolVersion);
    c.defaultPort = j.value("default_port", c.defaultPort);
    c.maxPlayers = j.value("max_players", c.maxPlayers);
    c.tickRate = j.value("tick_rate", c.tickRate);
    c.worldSeed = j.value("world_seed", c.worldSeed);
    c.playerModel = j.value("player_model", c.playerModel);
    c.breathSeconds = j.value("breath_seconds", c.breathSeconds);
    if (!(c.breathSeconds >= 1.0 && c.breathSeconds <= 255.0))
    {
        if (error) *error = "game.json: breath_seconds must be between 1 and 255";
        return std::nullopt;
    }
    if (j.contains("start"))
    {
        const auto& s = j["start"];
        const bool ok = s.is_object() && (!s.contains("place") || s["place"].is_string()) && (!s.contains("reach") || s["reach"].is_number());
        const std::string place = ok ? s.value("place", std::string("origin")) : std::string();
        c.start.inTown = place == "town";
        if (ok) c.start.reach = s.value("reach", c.start.reach);
        if ((place != "town" && place != "origin") || !(c.start.reach >= 0.0 && c.start.reach <= 32768.0))
        {
            if (error) *error = "game.json: start.place must be \"town\" or \"origin\" and start.reach 0..32768";
            return std::nullopt;
        }
    }
    if (j.contains("day") && j["day"].is_object())
    {
        c.day.minutes = j["day"].value("minutes", c.day.minutes);
        c.day.startHour = j["day"].value("start_hour", c.day.startHour);
    }
    if (!(c.day.minutes >= 0.0 && c.day.minutes <= 1440.0) || !(c.day.startHour >= 0.0 && c.day.startHour < 24.0))
    {
        if (error) *error = "game.json: day.minutes must be 0..1440 and day.start_hour 0..24";
        return std::nullopt;
    }
    try
    {
        if (j.contains("network"))
        {
            const auto& n = j["network"];
            c.network.aoiRadius = n.value("aoi_radius", c.network.aoiRadius);
            c.network.snapshotBudgetBytes = n.value("snapshot_budget_bytes", c.network.snapshotBudgetBytes);
            c.network.streamRadiusMax = n.value("stream_radius_max", c.network.streamRadiusMax);
            c.network.simRadius = n.value("sim_radius", c.network.simRadius);
            c.network.streamBudgetBytes = n.value("stream_budget_bytes", c.network.streamBudgetBytes);
            c.network.auditIntervalSeconds = n.value("audit_interval_seconds", c.network.auditIntervalSeconds);
            c.network.spawnRadius = n.value("spawn_radius", c.network.spawnRadius);
        }
        if (j.contains("stamina"))
        {
            const auto& s = j["stamina"];
            c.stamina.sprintPerSecond = s.value("sprint_per_second", c.stamina.sprintPerSecond);
            c.stamina.climbPerSecond = s.value("climb_per_second", c.stamina.climbPerSecond);
            c.stamina.hangPerSecond = s.value("hang_per_second", c.stamina.hangPerSecond);
            c.stamina.recoverFraction = s.value("recover_fraction", c.stamina.recoverFraction);
            const auto& st = c.stamina;
            if (!(st.sprintPerSecond >= 0.0 && st.climbPerSecond >= 0.0 && st.hangPerSecond >= 0.0 && st.sprintPerSecond <= 1000.0 &&
                    st.climbPerSecond <= 1000.0 && st.hangPerSecond <= 1000.0))
            {
                if (error) *error = "game.json: stamina costs must be between 0 and 1000 per second";
                return std::nullopt;
            }
            if (!(st.recoverFraction >= 0.0 && st.recoverFraction <= 1.0))
            {
                if (error) *error = "game.json: stamina.recover_fraction must be between 0 and 1";
                return std::nullopt;
            }
        }
        if (j.contains("wandering_mobs"))
        {
            const auto& w = j["wandering_mobs"];
            auto& m = c.wandering;
            m.perPlayer = w.value("per_player", m.perPlayer);
            m.spawnMin = w.value("spawn_min", m.spawnMin);
            m.spawnMax = w.value("spawn_max", m.spawnMax);
            m.despawn = w.value("despawn", m.despawn);
            m.interval = w.value("interval", m.interval);
            m.townMargin = w.value("town_margin", m.townMargin);
            m.roam = w.value("roam", m.roam);
            m.caveDepth = w.value("cave_depth", m.caveDepth);
            std::string bad;
            if (!(m.perPlayer >= 0.0 && m.perPlayer <= 64.0)) bad = "per_player must be 0..64";
            else if (!(m.spawnMin >= 8.0 && m.spawnMax >= m.spawnMin && m.spawnMax <= 256.0)) bad = "spawn_min must be >= 8 and spawn_max between spawn_min and 256";
            else if (!(m.despawn > m.spawnMax)) bad = "despawn must be more than spawn_max";
            else if (!(m.interval >= 0.5)) bad = "interval must be >= 0.5 seconds";
            else if (!(m.townMargin >= 0.0 && m.roam >= 1.0 && m.caveDepth >= 2.0)) bad = "town_margin must be >= 0, roam >= 1, cave_depth >= 2";
            if (!bad.empty())
            {
                if (error) *error = "game.json: wandering_mobs." + bad;
                return std::nullopt;
            }
        }
        if (j.contains("bank"))
        {
            const auto& b = j["bank"];
            if (b.contains("tab_prices")) c.bankTabPrices = b["tab_prices"].get<std::vector<u64>>();
            if (c.bankTabPrices.size() > 2 || std::any_of(c.bankTabPrices.begin(), c.bankTabPrices.end(), [](u64 v)
            { return v == 0 || v > 1000000000ull; }))
            {
                if (error) *error = "game.json: bank.tab_prices: at most two prices, each 1 .. 1000000000 gold";
                return std::nullopt;
            }
        }
        if (j.contains("durability"))
        {
            const auto& d = j["durability"];
            auto& m = c.durability;
            m.enabled = d.value("enabled", m.enabled);
            m.deathLoss = d.value("death_loss", m.deathLoss);
            m.repairRate = d.value("repair_rate", m.repairRate);
            if (m.deathLoss < 0 || m.deathLoss > 100 || !(m.repairRate >= 0.0 && m.repairRate <= 10.0))
            {
                if (error) *error = "game.json: durability.death_loss must be 0..100 and repair_rate 0..10";
                return std::nullopt;
            }
        }
        if (j.contains("travel"))
        {
            const auto& t = j["travel"];
            auto& m = c.travel;
            m.master = t.value("master", m.master);
            m.baseFee = t.value("base_fee", m.baseFee);
            m.feePer100m = t.value("fee_per_100m", m.feePer100m);
            m.maxFee = t.value("max_fee", m.maxFee);
            if (m.master.empty() || m.baseFee > 1000000 || m.feePer100m > 1000000 || m.maxFee < m.baseFee || m.maxFee > 1000000)
            {
                if (error) *error = "game.json: travel needs a master creature, fees of at most 1000000 gold and max_fee >= base_fee";
                return std::nullopt;
            }
        }
        if (j.contains("shifts"))
        {
            const auto& s = j["shifts"];
            auto& m = c.shifts;
            m.dayStart = s.value("day_start", m.dayStart);
            m.nightStart = s.value("night_start", m.nightStart);
            m.tavernUntil = s.value("tavern_until", m.tavernUntil);
            m.handoverLimitSeconds = s.value("handover_limit_seconds", m.handoverLimitSeconds);
            auto hour = [](double h)
            { return h >= 0.0 && h < 24.0; };
            if (!hour(m.dayStart) || !hour(m.nightStart) || !hour(m.tavernUntil) || m.dayStart == m.nightStart ||
                !(m.handoverLimitSeconds >= 5.0 && m.handoverLimitSeconds <= 600.0))
            {
                if (error) *error = "game.json: shifts hours must be 0..24 (day_start != night_start) and handover_limit_seconds 5..600";
                return std::nullopt;
            }
        }
        if (j.contains("priests"))
        {
            auto& m = c.priests;
            m.cooldownSeconds = j["priests"].value("cooldown_seconds", m.cooldownSeconds);
            if (!(m.cooldownSeconds >= 0.0 && m.cooldownSeconds <= 3600.0))
            {
                if (error) *error = "game.json: priests.cooldown_seconds must be 0..3600";
                return std::nullopt;
            }
        }
        if (j.contains("rumors"))
        {
            auto& m = c.rumors;
            m.cooldownSeconds = j["rumors"].value("cooldown_seconds", m.cooldownSeconds);
            m.range = j["rumors"].value("range", m.range);
            if (!(m.cooldownSeconds >= 0.0 && m.cooldownSeconds <= 3600.0) || !(m.range >= 1.0 && m.range <= 32.0))
            {
                if (error) *error = "game.json: rumors.cooldown_seconds must be 0..3600 and rumors.range 1..32";
                return std::nullopt;
            }
        }
        if (j.contains("bounties"))
        {
            auto& m = c.bounties;
            m.rotationMinutes = j["bounties"].value("rotation_minutes", m.rotationMinutes);
            m.minPosted = j["bounties"].value("min", m.minPosted);
            m.maxPosted = j["bounties"].value("max", m.maxPosted);
            if (!(m.rotationMinutes >= 1.0 && m.rotationMinutes <= 10080.0) || m.minPosted < 1 || m.maxPosted > 12 || m.minPosted > m.maxPosted)
            {
                if (error) *error = "game.json: bounties.rotation_minutes must be 1..10080, and 1 <= min <= max <= 12";
                return std::nullopt;
            }
        }
        if (j.contains("artificer")) c.artificer.voucher = j["artificer"].value("voucher", c.artificer.voucher);
        if (j.contains("companies"))
        {
            auto& m = c.companies;
            const long long cost = j["companies"].value("charter_cost", static_cast<long long>(m.charterCost));
            m.maxMembers = j["companies"].value("max_members", m.maxMembers);
            if (cost < 0 || cost > 1000000 || m.maxMembers < 2 || m.maxMembers > 500)
            {
                if (error) *error = "game.json: companies.charter_cost must be 0..1000000 and companies.max_members 2..500";
                return std::nullopt;
            }
            m.charterCost = static_cast<u64>(cost);
            const long long down = j["companies"].value("hall_down", static_cast<long long>(m.hallDown));
            const long long rent = j["companies"].value("hall_rent", static_cast<long long>(m.hallRent));
            m.rentDays = j["companies"].value("rent_days", m.rentDays);
            m.vaultTabs = j["companies"].value("vault_tabs", m.vaultTabs);
            if (m.vaultTabs < 1 || m.vaultTabs > 4)
            {
                if (error) *error = "game.json: companies.vault_tabs must be 1..4";
                return std::nullopt;
            }
            if (down < 0 || down > 1000000 || rent < 0 || rent > 1000000 || m.rentDays < 1 || m.rentDays > 90)
            {
                if (error) *error = "game.json: companies.hall_down and hall_rent must be 0..1000000 gold, rent_days 1..90";
                return std::nullopt;
            }
            m.hallDown = static_cast<u64>(down);
            m.hallRent = static_cast<u64>(rent);
            if (j["companies"].contains("ranks"))
            {
                const auto& rj = j["companies"]["ranks"];
                if (!rj.is_object())
                {
                    if (error) *error = "game.json: companies.ranks must be an object";
                    return std::nullopt;
                }
                static const char* kRankKeys[] = {"officer", "member", "initiate"};
                for (const auto& [key, v] : rj.items())
                {
                    const auto at = std::find_if(std::begin(kRankKeys), std::end(kRankKeys), [&](const char* k)
                    { return key == k; });
                    if (at == std::end(kRankKeys) || !v.is_object())
                    {
                        if (error) *error = "game.json: companies.ranks: '" + key + "' isn't officer, member or initiate (the leader may do everything)";
                        return std::nullopt;
                    }
                    auto& r = m.ranks[static_cast<size_t>(at - std::begin(kRankKeys)) + 1];
                    r.invite = v.value("invite", r.invite);
                    r.kick = v.value("kick", r.kick);
                    r.promote = v.value("promote", r.promote);
                    r.motd = v.value("motd", r.motd);
                    r.notes = v.value("notes", r.notes);
                    r.hall = v.value("hall", r.hall);
                    r.withdrawGold = v.value("withdraw_gold", r.withdrawGold);
                    r.withdrawItems = v.value("withdraw_items", r.withdrawItems);
                    if (r.withdrawGold < -1 || r.withdrawItems < -1)
                    {
                        if (error) *error = "game.json: companies.ranks." + key + ": withdraw_gold and withdraw_items are -1 (no limit) or more";
                        return std::nullopt;
                    }
                }
            }
        }
        if (j.contains("classes")) // Stage 14: resets at a Guildmaster
        {
            const auto& cj = j["classes"];
            auto& m = c.classes;
            if (!cj.is_object())
            {
                if (error) *error = "game.json: classes must be an object";
                return std::nullopt;
            }
            const long long t = cj.value("respec_talents", static_cast<long long>(m.respecTalents));
            const long long s = cj.value("respec_spec", static_cast<long long>(m.respecSpec));
            const long long a = cj.value("respec_all", static_cast<long long>(m.respecAll));
            const long long w = cj.value("respec_window", static_cast<long long>(m.respecWindow));
            if (t < 0 || t > 100000 || s < 0 || s > 100000 || a < 0 || a > 100000 || w < 0 || w > 2592000)
            {
                if (error) *error = "game.json: classes.respec_talents, respec_spec and respec_all must be 0..100000, respec_window 0..2592000";
                return std::nullopt;
            }
            m.respecTalents = static_cast<u64>(t);
            m.respecSpec = static_cast<u64>(s);
            m.respecAll = static_cast<u64>(a);
            m.respecWindow = static_cast<i64>(w);
        }
        if (j.contains("market")) // Stage 13: the player market
        {
            const auto& mj = j["market"];
            auto& m = c.market;
            const auto bad = [&](const char* what)
            {
                if (error) *error = std::string("game.json: market.") + what;
                return std::nullopt;
            };
            if (!mj.is_object()) return bad("must be an object");
            m.feePerDay = mj.value("fee_per_day", m.feePerDay);
            const long long feeMin = mj.value("fee_min", static_cast<long long>(m.feeMin));
            m.cut = mj.value("cut", m.cut);
            m.defaultDays = mj.value("default_days", m.defaultDays);
            m.maxListings = mj.value("max_listings", m.maxListings);
            const long long maxPrice = mj.value("max_price", static_cast<long long>(m.maxPrice));
            const long long stallRent = mj.value("stall_rent", static_cast<long long>(m.stallRent));
            m.stallMaxDays = mj.value("stall_max_days", m.stallMaxDays);
            m.stallSlots = mj.value("stall_slots", m.stallSlots);
            m.stallCut = mj.value("stall_cut", m.stallCut);
            m.consignCut = mj.value("consign_cut", m.consignCut);
            m.consignDays = mj.value("consign_days", m.consignDays);
            m.consignMax = mj.value("consign_max", m.consignMax);
            m.searchBurst = mj.value("search_burst", m.searchBurst);
            m.searchEvery = mj.value("search_every", m.searchEvery);
            m.listBurst = mj.value("list_burst", m.listBurst);
            m.listEvery = mj.value("list_every", m.listEvery);
            if (mj.contains("days"))
            {
                m.days.clear();
                if (!mj["days"].is_array()) return bad("days must be a list of whole days");
                for (const auto& d : mj["days"])
                    if (d.is_number_integer()) m.days.push_back(d.get<int>());
                    else return bad("days must be a list of whole days");
            }
            if (!(m.feePerDay >= 0.0 && m.feePerDay <= 0.2)) return bad("fee_per_day must be 0..0.2");
            if (feeMin < 0 || feeMin > 1000) return bad("fee_min must be 0..1000");
            if (!(m.cut >= 0.0 && m.cut <= 0.5)) return bad("cut must be 0..0.5");
            if (m.days.empty() || m.days.size() > 8) return bad("days must list 1 to 8 durations");
            for (const int d : m.days)
                if (d < 1 || d > 30) return bad("days must each be 1..30");
            if (std::find(m.days.begin(), m.days.end(), m.defaultDays) == m.days.end()) return bad("default_days must be one of days");
            if (m.maxListings < 1 || m.maxListings > 200) return bad("max_listings must be 1..200");
            if (maxPrice < 1 || maxPrice > 1000000000) return bad("max_price must be 1..1000000000");
            if (stallRent < 0 || stallRent > 100000) return bad("stall_rent must be 0..100000");
            if (m.stallMaxDays < 1 || m.stallMaxDays > 30) return bad("stall_max_days must be 1..30");
            if (m.stallSlots < 1 || m.stallSlots > 24) return bad("stall_slots must be 1..24");
            if (!(m.stallCut >= 0.0 && m.stallCut <= 0.5)) return bad("stall_cut must be 0..0.5");
            if (!(m.consignCut >= 0.0 && m.consignCut <= 0.5)) return bad("consign_cut must be 0..0.5");
            if (m.consignDays < 1 || m.consignDays > 30) return bad("consign_days must be 1..30");
            if (m.consignMax < 1 || m.consignMax > 50) return bad("consign_max must be 1..50");
            if (m.searchBurst < 1 || m.searchBurst > 100) return bad("search_burst must be 1..100");
            if (!(m.searchEvery >= 0.0 && m.searchEvery <= 60.0)) return bad("search_every must be 0..60");
            if (m.listBurst < 1 || m.listBurst > 200) return bad("list_burst must be 1..200");
            if (!(m.listEvery >= 0.0 && m.listEvery <= 600.0)) return bad("list_every must be 0..600");
            if (mj.contains("npc"))
            { // milestone 10: the NPC market
                const auto& nj = mj["npc"];
                if (!nj.is_object()) return bad("npc must be an object");
                auto& n = m.npc;
                n.enabled = nj.value("enabled", n.enabled);
                n.interval = nj.value("interval", n.interval);
                const long long dailyGold = nj.value("daily_gold", static_cast<long long>(n.dailyGold));
                n.listDays = nj.value("list_days", n.listDays);
                n.maxLots = nj.value("max_lots", n.maxLots);
                n.seller = nj.value("seller", n.seller);
                n.sellMin = nj.value("sell_min", n.sellMin);
                n.sellMax = nj.value("sell_max", n.sellMax);
                n.buyMax = nj.value("buy_max", n.buyMax);
                n.refStart = nj.value("ref_start", n.refStart);
                n.refMin = nj.value("ref_min", n.refMin);
                n.refMax = nj.value("ref_max", n.refMax);
                n.refSales = nj.value("ref_sales", n.refSales);
                if (n.interval < 10 || n.interval > 86400) return bad("npc.interval must be 10..86400 seconds");
                if (dailyGold < 0 || dailyGold > 10000000) return bad("npc.daily_gold must be 0..10000000");
                if (n.listDays < 1 || n.listDays > 30) return bad("npc.list_days must be 1..30");
                if (n.maxLots < 1 || n.maxLots > 20) return bad("npc.max_lots must be 1..20");
                if (n.seller.empty() || n.seller.size() > 32) return bad("npc.seller must be 1..32 letters");
                if (!(n.sellMin >= 0.1 && n.sellMax <= 10.0 && n.sellMin <= n.sellMax)) return bad("npc.sell_min..sell_max must be within 0.1..10, in order");
                if (!(n.buyMax >= 0.0 && n.buyMax < n.sellMin)) return bad("npc.buy_max must be 0.. and below sell_min");
                if (!(n.refMin >= 0.1 && n.refMax <= 100.0 && n.refMin <= n.refStart && n.refStart <= n.refMax))
                    return bad("npc.ref_min <= ref_start <= ref_max must be within 0.1..100");
                if (n.refSales < 1 || n.refSales > 100) return bad("npc.ref_sales must be 1..100");
                n.dailyGold = static_cast<u64>(dailyGold);
            }
            m.feeMin = static_cast<u64>(feeMin);
            m.maxPrice = static_cast<u64>(maxPrice);
            m.stallRent = static_cast<u64>(stallRent);
        }
        if (j.contains("gathering"))
        {
            c.gathering.sharedSeconds = j["gathering"].value("shared_seconds", c.gathering.sharedSeconds);
            if (!(c.gathering.sharedSeconds >= 0.0f && c.gathering.sharedSeconds <= 3600.0f))
            {
                if (error) *error = "game.json: gathering.shared_seconds must be 0..3600";
                return std::nullopt;
            }
        }
        if (j.contains("player_stats") && j["player_stats"].is_object())
            for (const auto& [k, v] : j["player_stats"].items())
                if (v.is_number()) c.playerStats[k] = v.get<double>();
        if (j.contains("load_test"))
        {
            const auto& l = j["load_test"];
            c.loadTest.tickAvgMs = l.value("tick_avg_ms", c.loadTest.tickAvgMs);
            c.loadTest.tickMaxMs = l.value("tick_max_ms", c.loadTest.tickMaxMs);
            c.loadTest.tickP99Ms = l.value("tick_p99_ms", c.loadTest.tickP99Ms);
            c.loadTest.downKBps = l.value("down_kbps", c.loadTest.downKBps);
            c.loadTest.upKBps = l.value("up_kbps", c.loadTest.upKBps);
            c.loadTest.clientFrameP99Ms = l.value("client_frame_p99_ms", c.loadTest.clientFrameP99Ms);
        }
    }
    catch (const nlohmann::json::exception& e)
    {
        if (error) *error = std::string("game.json: ") + e.what();
        return std::nullopt;
    }
    if (c.network.aoiRadius < 16.0f || c.network.aoiRadius > 512.0f || c.network.snapshotBudgetBytes < 64 ||
        c.network.streamRadiusMax < 2 || c.network.streamRadiusMax > 24 || c.network.simRadius < 1 || c.network.simRadius > 6)
    {
        if (error) *error = "game.json: network settings out of range (aoi_radius 16..512, snapshot_budget_bytes >= 64, "
                            "stream_radius_max 2..24, sim_radius 1..6)";
        return std::nullopt;
    }
    if (c.tickRate == 0 || c.maxPlayers == 0)
    {
        if (error) *error = "game.json: tick_rate and max_players must be > 0";
        return std::nullopt;
    }
    return c;
}

ParseResult<BlockDef> parseBlockDefs(std::string_view jsonText)
{
    ParseResult<BlockDef> res;
    auto j = nlohmann::json::parse(jsonText, nullptr, false);
    if (j.is_discarded() || !j.contains("blocks") || !j["blocks"].is_array())
    {
        res.errors.push_back("expected { \"blocks\": [...] }");
        return res;
    }
    std::set<MaterialId> seenIds;
    std::set<std::string> seenNames;
    for (const auto& b : j["blocks"]) try
        {
            BlockDef d;
            if (!b.contains("id") || !b["id"].is_number_unsigned() || !b.contains("name") || !b["name"].is_string())
            {
                res.errors.push_back("block needs unsigned 'id' and string 'name'");
                continue;
            }
            const auto id = b["id"].get<u32>();
            d.name = b["name"].get<std::string>();
        // 4095 is reserved for the stamp "keep terrain" sentinel (ADR-0008).
            if (id >= kMaxMaterial)
            {
                res.errors.push_back(d.name + ": id must be below 4095 (12-bit range, 4095 reserved)");
                continue;
            }
            d.id = static_cast<MaterialId>(id);
            d.solid = b.value("solid", d.solid);
            d.allowPartial = b.value("allow_partial", d.allowPartial);
            d.allowRamp = b.value("allow_ramp", d.allowRamp);
            if (b.contains("debug_color"))
            {
                const auto& c = b["debug_color"];
                if (c.is_string())
                {
                    auto parsed = parseColor(c.get<std::string>());
                    if (!parsed)
                    {
                        res.errors.push_back(d.name + ": debug_color must be \"#RRGGBB\" or \"#RRGGBBAA\"");
                        continue;
                    }
                    d.debugColor = *parsed;
                }
                else
                {
                    d.debugColor = c.get<u32>();
                }
            }
            d.tintNoise = b.value("tint_noise", d.tintNoise);
            const std::string render = b.value("render", std::string(d.id == 0 ? "none" : "cube"));
            if (render == "cube") d.render = BlockRender::Cube;
            else if (render == "post") d.render = BlockRender::Post;
            else if (render == "cross") d.render = BlockRender::Cross;
            else if (render == "none") d.render = BlockRender::None;
            else if (render == "liquid") d.render = BlockRender::Liquid;
            else if (render == "model") d.render = BlockRender::Model;
            else if (render == "foliage") d.render = BlockRender::Foliage;
            else
            {
                res.errors.push_back(d.name + ": render must be cube, post, cross, liquid, model, foliage or none");
                continue;
            }
            if (d.render == BlockRender::Foliage)
            {
                d.allowPartial = false;
                d.allowRamp = false;
            }
            if (d.render == BlockRender::Model)
            {
                d.model = b.value("model", std::string());
                if (d.model.empty())
                {
                    res.errors.push_back(d.name + ": a model block needs \"model\" (a path under assets/models, without .bqmodel)");
                    continue;
                }
                d.allowPartial = false; // a model block is always a whole cell
                d.allowRamp = false;
                if (b.contains("connect"))
                {
                    const auto& c = b["connect"];
                    if (!c.is_object() || (c.contains("model") && (!c["model"].is_string() || c["model"].get<std::string>().empty())))
                    {
                        res.errors.push_back(d.name + ": connect must be { \"model\": ..., \"group\": ..., \"solid\": true }");
                        continue;
                    }
                    d.connectModel = c.value("model", std::string());
                    d.connectGroup = c.value("group", d.name);
                    d.connectSolid = c.value("solid", true);
                }
            }
            else if (b.contains("model") || b.contains("connect"))
            {
                res.errors.push_back(d.name + ": \"model\" and \"connect\" need \"render\": \"model\"");
                continue;
            }
            if (d.render == BlockRender::Liquid)
            {
                if (b.value("solid", false))
                {
                    res.errors.push_back(d.name + ": liquid blocks must not be solid");
                    continue;
                }
                d.solid = false; // a liquid is never solid; "solid" may be left out
                d.allowPartial = true; // flowing levels are stored as partial heights
                d.allowRamp = false;
                if (b.contains("flow_range"))
                {
                    if (!b["flow_range"].is_number_integer())
                    {
                        res.errors.push_back(d.name + ": flow_range must be an integer in 0..3");
                        continue;
                    }
                    d.flowRange = b["flow_range"].get<int>();
                    if (d.flowRange < 0 || d.flowRange > 3)
                    {
                        res.errors.push_back(d.name + ": flow_range must be 0..3");
                        continue;
                    }
                }
            }
            else if (b.contains("flow_range"))
            {
                res.errors.push_back(d.name + ": \"flow_range\" needs \"render\": \"liquid\"");
                continue;
            }
            if (b.contains("contact_damage"))
            {
                if (!b["contact_damage"].is_number())
                {
                    res.errors.push_back(d.name + ": contact_damage must be a number");
                    continue;
                }
                d.contactDamage = b["contact_damage"].get<float>();
                if (d.contactDamage < 0.0f || d.contactDamage > 10000.0f)
                {
                    res.errors.push_back(d.name + ": contact_damage must be 0..10000");
                    continue;
                }
            }
            if (b.contains("post_size") && b["post_size"].is_array() && b["post_size"].size() == 2)
            {
                d.postWidth = b["post_size"][0].get<float>();
                d.postHeight = b["post_size"][1].get<float>();
            }
            if (b.contains("textures"))
            {
                const auto& t = b["textures"];
                if (!t.is_object())
                {
                    res.errors.push_back(d.name + ": textures must be an object");
                    continue;
                }
                std::vector<std::pair<std::string, std::string>> keys;
                bool ok = true;
                for (const auto& [k, v] : t.items())
                {
                    if (!v.is_string())
                    {
                        ok = false;
                        break;
                    }
                    keys.emplace_back(k, v.get<std::string>());
                }
                if (!ok)
                {
                    res.errors.push_back(d.name + ": texture ids must be strings");
                    continue;
                }
                if (auto err = resolveFaceTextures(keys, d.faceTextures); !err.empty())
                {
                    res.errors.push_back(d.name + ": " + err);
                    continue;
                }
            }
            if (d.tintNoise < 0.0f || d.tintNoise > 0.5f)
            {
                res.errors.push_back(d.name + ": tint_noise must be 0..0.5");
                continue;
            }
            if (b.contains("light"))
            {
                const auto& l = b["light"];
                if (!l.is_object())
                {
                    res.errors.push_back(d.name + ": light must be an object");
                    continue;
                }
                BlockLight light;
                if (l.contains("color"))
                {
                    const auto& c = l["color"];
                    if (!c.is_array() || c.size() != 3)
                    {
                        res.errors.push_back(d.name + ": light.color must be [r,g,b]");
                        continue;
                    }
                    for (size_t i = 0; i < 3; ++i) light.color[i] = c[i].get<float>();
                }
                light.radius = l.value("radius", light.radius);
                light.intensity = l.value("intensity", light.intensity);
                light.flicker = l.value("flicker", light.flicker);
                if (light.radius <= 0.0f || light.radius > 32.0f)
                {
                    res.errors.push_back(d.name + ": light.radius must be 0..32");
                    continue;
                }
                d.light = light;
            }
            if (b.contains("particles"))
            {
                const auto& p = b["particles"];
                BlockParticles bp;
                if (p.is_string())
                {
                    bp.effect = p.get<std::string>();
                }
                else if (p.is_object())
                {
                    bp.effect = p.value("effect", std::string{});
                    if (p.contains("offset"))
                    {
                        const auto& o = p["offset"];
                        if (!o.is_array() || o.size() != 3 || !o[0].is_number() || !o[1].is_number() || !o[2].is_number())
                        {
                            res.errors.push_back(d.name + ": particles.offset must be [x,y,z]");
                            continue;
                        }
                        for (size_t i = 0; i < 3; ++i) bp.offset[i] = o[i].get<float>();
                    }
                }
                else
                {
                    res.errors.push_back(d.name + ": particles must be an object or string");
                    continue;
                }
                if (bp.effect.empty())
                {
                    res.errors.push_back(d.name + ": particles.effect must not be empty");
                    continue;
                }
                d.particles = std::move(bp);
            }
            d.replaceable = b.value("replaceable", false);
            if (d.replaceable && d.solid)
            {
                res.errors.push_back(d.name + ": replaceable blocks must not be solid");
                continue;
            }
            d.climbable = b.value("climbable", false);
            if (d.climbable && !d.solid)
            {
                res.errors.push_back(d.name + ": climbable blocks must be solid");
                continue;
            }
            if (b.contains("gather"))
            {
                const auto& g = b["gather"];
                if (!g.is_object())
                {
                    res.errors.push_back(d.name + ": gather must be an object");
                    continue;
                }
                GatherDef gd;
                gd.seconds = g.value("seconds", gd.seconds);
                gd.depleted = g.value("depleted", gd.depleted);
                gd.regrowSeconds = g.value("regrow_seconds", gd.regrowSeconds);
                gd.sharedSeconds = g.value("shared_seconds", gd.sharedSeconds);
                gd.tool = g.value("tool", gd.tool);
                gd.toolRequired = g.value("tool_required", gd.toolRequired);
                gd.model = g.value("model", gd.model);
                gd.skill = g.value("skill", gd.skill);
                gd.xp = g.value("xp", gd.xp);
                gd.minLevel = g.value("min_level", gd.minLevel);
                bool bad = gd.xp > 100000 || gd.minLevel < 1 || gd.minLevel > 99 || gd.sharedSeconds > 3600.0f;
                for (const auto& dr : g.value("drops", nlohmann::json::array()))
                {
                    GatherDrop drop;
                    drop.item = dr.at("item").get<std::string>();
                    drop.min = dr.value("min", 1u);
                    drop.max = dr.value("max", drop.min);
                    drop.chance = dr.value("chance", 1.0f);
                    if (drop.max < drop.min || drop.max > 64 || drop.chance <= 0.0f || drop.chance > 1.0f) bad = true;
                    gd.drops.push_back(std::move(drop));
                }
                if (bad || gd.drops.empty() || gd.seconds <= 0.0f || gd.seconds > 60.0f || gd.regrowSeconds < 0.0f)
                {
                    res.errors.push_back(d.name + ": gather needs drops (min <= max <= 64, chance 0..1), seconds 0..60, regrow_seconds >= 0");
                    continue;
                }
                d.gather = std::move(gd);
            }
            if (b.contains("loot"))
            {
                const auto& l = b["loot"];
                LootSourceDef ld;
                ld.table = l.at("table").get<std::string>();
                ld.opened = l.value("opened", std::string());
                ld.refillSeconds = l.value("refill_seconds", ld.refillSeconds);
                if (ld.table.empty() || ld.opened.empty())
                {
                    res.errors.push_back(d.name + ": loot needs table and opened");
                    continue;
                }
                d.loot = std::move(ld);
            }
            if (b.contains("toggle"))
            {
                const auto& t = b["toggle"];
                BlockToggle tg;
                if (t.is_object())
                {
                    tg.to = t.value("to", std::string());
                    tg.revertSeconds = t.value("revert_seconds", 0.0f);
                    tg.hint = t.value("hint", std::string());
                }
                if (tg.to.empty() || tg.to == d.name || !(tg.revertSeconds >= 0.0f && tg.revertSeconds <= 3600.0f))
                {
                    res.errors.push_back(d.name + ": toggle must be { \"to\": another block, \"revert_seconds\": 0..3600, \"hint\": ... }");
                    continue;
                }
                if (d.loot || d.gather)
                {
                    res.errors.push_back(d.name + ": a toggle block can't also be loot or a gather node");
                    continue;
                }
                d.toggle = std::move(tg);
            }
            if (!seenIds.insert(d.id).second)
            {
                res.errors.push_back(d.name + ": duplicate id");
                continue;
            }
            if (!seenNames.insert(d.name).second)
            {
                res.errors.push_back(d.name + ": duplicate name");
                continue;
            }
            res.items.push_back(std::move(d));
        }
        catch (const nlohmann::json::exception& e)
        {
            res.errors.push_back(std::string("block has a field of the wrong type: ") + e.what());
        }
    return res;
}

u64 GameConfig::ClassesConfig::respecCost(int kind, int level, int resetsInWindow) const
{
    const u64 per = kind <= 0 ? respecTalents : kind == 1 ? respecSpec :
                                                            respecAll;
    const int doublings = std::clamp(resetsInWindow, 0, 20);
    return per * static_cast<u64>(std::max(1, level)) << doublings;
}

} // namespace bq
