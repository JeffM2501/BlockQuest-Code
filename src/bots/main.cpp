// BlockQuest load-test harness: N simulated players over real ENet (docs/LOAD_TESTING.md).
//
//   Bots --count 128 [--connect 127.0.0.1:27015] [--seconds 120] [--hub-share 0.5]
//        [--spread 600] [--hub-radius 60] [--stream-radius 6] [--join-rate 32] [--summary-out FILE]
//        [--master-url URL]  each bot signs in to that Master Server first, by its dev login
//
// The server must run with --allow-debug-spawn so bots can choose where they appear.
#include "bq/core/Clock.h"
#include "bq/core/CommandLine.h"
#include "bq/core/Log.h"
#include "bq/core/Platform.h"
#include "bq/game/GameContent.h"
#include "bq/net/MasterClient.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/NodeIndex.h"
#include "bq/vfs/AssetSystem.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <set>
#include <cmath>
#include <fstream>
#include <memory>
#include <random>
#include <thread>

using namespace bq;

namespace
{

// "avg 12 ms, p50 10, p99 30, max 31" of some seconds.
std::string spreadMs(std::vector<double> v)
{
    if (v.empty()) return "none";
    std::sort(v.begin(), v.end());
    double sum = 0.0;
    for (const double x : v) sum += x;
    const auto at = [&](double q)
    { return 1000.0 * v[std::min(v.size() - 1, static_cast<size_t>(q * static_cast<double>(v.size())))]; };
    return std::format("avg {:.0f} ms, p50 {:.0f}, p99 {:.0f}, max {:.0f}", 1000.0 * sum / static_cast<double>(v.size()), at(0.5), at(0.99), 1000.0 * v.back());
}

} // namespace

int main(int argc, char** argv)
{
    CommandLine cli(argc, argv);
    if (cli.getOr("log", "") == "debug") log::setMinLevel(log::Level::Debug);
    else log::setMinLevel(log::Level::Warn); // 128 bots would drown the console in connect logs

    vfs::AssetSystem assets;
    if (!vfs::initAssetSystem(assets, cli)) return 1;
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    if (!content)
    {
        std::fprintf(stderr, "content load failed: %s\n", err.c_str());
        return 1;
    }

    const int count = std::clamp(cli.getIntOr("count", 16), 1, 512);
    const double seconds = cli.getIntOr("seconds", 60);
    const float hubShare = std::clamp(std::stof(cli.getOr("hub-share", "0.5")), 0.0f, 1.0f);
    const float spread = static_cast<float>(cli.getIntOr("spread", 600));
    const float hubRadius = static_cast<float>(cli.getIntOr("hub-radius", 60));
    const u8 streamRadius = static_cast<u8>(std::clamp(cli.getIntOr("stream-radius", 6), 2, 24));
    const double joinRate = std::max(1, cli.getIntOr("join-rate", 32)); // bots per second
    std::string host = "127.0.0.1";
    u16 port = content->config.defaultPort;
    if (auto c = cli.get("connect"))
    {
        const auto colon = c->rfind(':');
        host = c->substr(0, colon);
        if (colon != std::string::npos)
        {
            unsigned p = port;
            std::from_chars(c->data() + colon + 1, c->data() + c->size(), p);
            port = static_cast<u16>(p);
        }
    }

    // --master-url (Stage 16 milestone 13): a Master Server player each, eight signing in at a time,
    // before the run's clock starts.
    const std::string masterUrl = cli.getOr("master-url", "");
    std::vector<std::string> tokens(static_cast<size_t>(count), cli.getOr("session-token", ""));
    std::vector<double> signIns;
    if (!masterUrl.empty())
    {
        std::vector<double> took(static_cast<size_t>(count), 0.0);
        std::vector<std::string> errors(static_cast<size_t>(count));
        std::atomic<int> next{0};
        std::vector<std::thread> workers;
        for (int w = 0; w < std::min(count, 8); ++w)
            workers.emplace_back([&]
            {
                for (int i = next++; i < count; i = next++)
                {
                    const size_t k = static_cast<size_t>(i);
                    const std::string name = std::format("bot{:03}", i + 1);
                    const auto t0 = Clock::now();
                    auto r = net::masterDevLogin(masterUrl, name, name);
                    took[k] = secondsSince(t0);
                    tokens[k] = std::move(r.token);
                    if (!r.ok) errors[k] = r.error.empty() ? "refused" : r.error;
                }
            });
        for (auto& w : workers) w.join();
        for (int i = 0; i < count; ++i)
        {
            const size_t k = static_cast<size_t>(i);
            if (errors[k].empty()) signIns.push_back(took[k]);
            else std::fprintf(stderr, "bot %d couldn't sign in: %s\n", i + 1, errors[k].c_str());
        }
        std::printf("Master Server %s: %zu of %d bots signed in, %s\n", masterUrl.c_str(), signIns.size(), count, spreadMs(signIns).c_str());
    }

    // --gather: bots walk to nearby resource nodes and gather them (exercises actions, gather
    // timers, BlockUpdate fan-out and regrow under load).
    std::unique_ptr<sim::NodeIndex> nodes;
    if (cli.has("gather")) nodes = std::make_unique<sim::NodeIndex>(*content);

    std::mt19937 rng(static_cast<u32>(cli.getIntOr("seed", 7)));
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    std::vector<std::unique_ptr<sim::BotClient>> bots;
    const int hubCount = static_cast<int>(std::lround(static_cast<float>(count) * hubShare));
    for (int i = 0; i < count; ++i)
    {
        sim::BotConfig b;
        b.host = host;
        b.port = port;
        b.name = std::format("bot{:03}", i + 1);
        b.sessionToken = tokens[static_cast<size_t>(i)]; // Stage 16: for --auth master servers (--session-token: one player, so up to its character limit)
        b.contentHash = content->contentHash;
        b.streamRadius = streamRadius;
        b.hub = i < hubCount;
        b.hubRadius = hubRadius;
        b.spread = spread;
        b.seed = static_cast<u32>(i * 7919 + 13);
        const float a = unit(rng) * 6.2831853f;
        const float r = std::sqrt(unit(rng)) * (b.hub ? hubRadius : spread);
        b.spawn = {std::cos(a) * r, std::sin(a) * r};
        b.nodes = nodes.get();
        b.combat = cli.has("combat") || cli.has("dungeon");
        // --dungeon (Stage 5): every other bot heads for the dev portal (server --dungeon-portal) and
        // fights in the instance its group gets.
        if (cli.has("dungeon") && i % 2 == 0) b.portal = glm::vec3(-7.5f, 0.0f, 8.5f);
        bots.push_back(std::make_unique<sim::BotClient>(b));
    }

    // Stage 6A. --social: bots form parties of four, chat now and then, and pairs trade items.
    // --reconnect: bots that lose the server (a restart) come back and check their progress
    // survived: level, gold and bag contents (docs/LOAD_TESTING.md).
    const bool social = cli.has("social");
    const bool reconnect = cli.has("reconnect");
    struct SocialState
    {
        bool invited = false, answered = false;
        double nextChat = 0.0, nextTrade = 0.0;
        u32 tradeAt = 0; // trade step for pair leaders
        int walkTicks = 0;
    };
    std::vector<SocialState> soc(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i)
    {
        soc[static_cast<size_t>(i)].nextChat = 10.0 + unit(rng) * 20.0;
        soc[static_cast<size_t>(i)].nextTrade = 20.0 + unit(rng) * 10.0;
    }
    u64 chatsSent = 0, partiesFormed = 0, tradesDone = 0;
    // Stage 12 milestone 13. --community (with a server started with --community-load): each bot
    // befriends the next --friends bots (default 100), asks /who now and then, and mails others.
    const bool community = cli.has("community");
    const int friendGoal = std::clamp(static_cast<int>(cli.getIntOr("friends", 100)), 0, std::min(count - 1, 100));
    struct CommunityState
    {
        int friendsAsked = 0;
        double nextFriend = 0.0, nextWho = 0.0, nextMail = 0.0;
    };
    std::vector<CommunityState> com(static_cast<size_t>(count));
    for (auto& c : com)
    {
        c.nextFriend = static_cast<double>(count) / joinRate + 3.0 + unit(rng) * 2.0; // everyone has logged in once
        c.nextWho = 10.0 + unit(rng) * 20.0;
        c.nextMail = 10.0 + unit(rng) * 10.0;
    }
    u64 whoAsked = 0, lettersSent = 0;
    // Stage 13 milestone 13. --market (with a server started with --market-load, which lets Broker 0
    // be used from anywhere): each bot searches every 3-6 s, lists something from its bag every
    // 15-30 s and buys a row it found every 8-16 s; every 20 s, 16 bots race to buy one listing.
    const bool market = cli.has("market");
    struct MarketBot
    {
        double nextSearch = 0.0, nextList = 0.0, nextBuy = 0.0;
    };
    std::vector<MarketBot> mkt(static_cast<size_t>(count));
    for (auto& m : mkt)
    {
        m.nextSearch = 5.0 + unit(rng) * 3.0;
        m.nextList = 8.0 + unit(rng) * 15.0;
        m.nextBuy = 12.0 + unit(rng) * 8.0;
    }
    enum class MarketAsk : u8 { Search, List, Buy, Race };
    struct MarketPending
    {
        size_t bot = 0;
        const sim::BotClient* client = nullptr; // the object asked (a reconnect replaces it)
        u32 id = 0;
        MarketAsk ask = MarketAsk::Search;
        int race = -1;
        double at = 0.0;
    };
    std::vector<MarketPending> marketPending;
    std::vector<int> raceWins; // winners per race
    double nextRace = static_cast<double>(count) / joinRate + 15.0;
    u64 searchesSent = 0, searchesOk = 0, listed = 0, bought = 0, raceLost = 0, slowed = 0, marketRefused = 0;
    static const char* kQueries[] = {"", "", "ore", "iron", "ingot", "potion", "hide", "sword", "plank", "herb", "ring", "cloth"};
    struct Expect { int level = 0; u64 gold = 0; u32 items = 0; bool checked = false; };
    std::vector<std::optional<Expect>> expect(static_cast<size_t>(count));
    std::vector<double> lostAt(static_cast<size_t>(count), -1.0);
    std::vector<int> drops(static_cast<size_t>(count), 0); // times each bot lost the server
    int reconnected = 0, kept = 0, lostProgress = 0;
    sim::BotStats retired; // stats of bot objects replaced on reconnect
    std::vector<double> lobbies, welcomes, lobbiesAgain, welcomesAgain; // login times: the first, and after a restart
    std::vector<bool> loginCounted(static_cast<size_t>(count), false), joined(static_cast<size_t>(count), false);
    auto itemTotal = [](const Inventory& inv)
    {
        u32 n = 0;
        for (int r = 0; r < kInventorySlots; ++r)
        {
            if (const auto* st = std::get_if<ItemStack>(&inv.at(r))) n += st->count;
            else if (std::holds_alternative<GearInstance>(inv.at(r))) ++n;
        }
        for (int e = 0; e < kEquipSlots; ++e) n += std::holds_alternative<std::monostate>(inv.at(kEquipBase + e)) ? 0u : 1u;
        return n;
    };
    std::printf("Bots: %d (%d hub, %d explorers) -> %s:%u for %.0f s, stream radius %u, joining %.0f/s%s\n", count, hubCount,
        count - hubCount, host.c_str(), port, seconds, streamRadius, joinRate, nodes ? ", gathering" : cli.has("combat") ? ", fighting" :
                                                                                                                           "");

    const volatile bool& quit = platform::installShutdownSignalHandler();
    const auto start = Clock::now();
    int started = 0;
    double lastReport = 0.0;
    double frameMaxMs = 0.0;
    while (!quit)
    {
        const auto frameStart = Clock::now();
        const double now = secondsSince(start);
        if (now >= seconds) break;
        while (started < count && now * joinRate >= started)
        {
            if (!bots[static_cast<size_t>(started)]->start()) std::fprintf(stderr, "bot %d failed to start\n", started + 1);
            ++started;
        }
        for (int i = 0; i < started; ++i)
        {
            const size_t k = static_cast<size_t>(i);
            bots[k]->update(now);
            if (loginCounted[k] || !bots[k]->connected()) continue;
            loginCounted[k] = true;
            const auto s = bots[k]->stats();
            if (s.lobbyAfter >= 0.0) (joined[k] ? lobbiesAgain : lobbies).push_back(s.lobbyAfter);
            (joined[k] ? welcomesAgain : welcomes).push_back(s.welcomeAfter);
            joined[k] = true;
        }

        if (social)
            for (int i = 0; i < started; ++i)
            {
                auto& b = *bots[static_cast<size_t>(i)];
                auto& st = soc[static_cast<size_t>(i)];
                if (!b.connected() || !b.character()) continue;
                const int lead = i - i % 4;
                if (i == lead && !st.invited && now > 6.0)
                {
                    st.invited = true;
                    for (int m = lead + 1; m < std::min(count, lead + 4); ++m)
                        b.sendAction(net::ActionKind::PartyInvite, {}, {bots[static_cast<size_t>(m)]->config().name});
                }
                if (i != lead && !st.answered && b.partyInvite())
                {
                    st.answered = true;
                    b.sendAction(net::ActionKind::PartyRespond, {1});
                }
                if (i == lead && b.party() && b.party()->members.size() >= 2 && st.answered == false)
                {
                    st.answered = true; // count each party once
                    ++partiesFormed;
                }
                if (now >= st.nextChat)
                {
                    st.nextChat = now + 20.0 + unit(rng) * 20.0;
                    b.sendChat(b.party() ? net::ChatChannel::Party : net::ChatChannel::Say, std::format("{} checking in at {:.0f}s", b.config().name, now));
                    ++chatsSent;
                }
                // Pairs (8k, 8k + 1): the partner walks over, then they trade their first bag items.
                if (i % 8 == 0 && i + 1 < started && now >= st.nextTrade)
                {
                    auto& o = *bots[static_cast<size_t>(i + 1)];
                    if (!o.connected() || b.realm() != o.realm()) continue;
                    const float apart = glm::length(o.position() - b.position());
                    auto giveUp = [&]
                    {
                        o.setGoal(std::nullopt);
                        if (b.trade() && b.trade()->phase != net::TradePhase::Closed) b.sendAction(net::ActionKind::TradeCancel);
                        st.tradeAt = 0;
                        st.nextTrade = now + 30.0 + unit(rng) * 15.0;
                    };
                    switch (st.tradeAt)
                    {
                        case 0: // walk together (up to ~20 s)
                            if (apart > 3.5f)
                            {
                                o.setGoal(b.position());
                                st.nextTrade = now + 1.0;
                                if (++st.walkTicks > 20)
                                {
                                    st.walkTicks = 0;
                                    giveUp();
                                }
                                break;
                            }
                            st.walkTicks = 0;
                            o.setGoal(std::nullopt);
                            b.sendAction(net::ActionKind::TradeRequest, {}, {o.config().name});
                            st.tradeAt = 1;
                            st.nextTrade = now + 0.5;
                            break;
                        case 1:
                            o.sendAction(net::ActionKind::TradeRespond, {1});
                            st.tradeAt = 2;
                            st.nextTrade = now + 0.5;
                            break;
                        case 2:
                            for (int s = 0; s < kInventorySlots; ++s)
                                if (!std::holds_alternative<std::monostate>(b.inventory().at(s)))
                                {
                                    b.sendAction(net::ActionKind::TradeOffer, {0, s});
                                    break;
                                }
                            st.tradeAt = 3;
                            st.nextTrade = now + 0.5;
                            break;
                        case 3:
                            if (b.trade() && b.trade()->phase == net::TradePhase::Open)
                            {
                                b.sendAction(net::ActionKind::TradeAccept);
                                o.sendAction(net::ActionKind::TradeAccept);
                                st.tradeAt = 4;
                                st.nextTrade = now + 1.0;
                            }
                            else
                            {
                                giveUp(); // out of range, in combat, or busy: try again later
                            }
                            break;
                        default:
                            if (b.trade() && b.trade()->phase == net::TradePhase::Closed && b.trade()->message == "Trade complete") ++tradesDone;
                            giveUp();
                            break;
                    }
                }
            }

        if (community)
            for (int i = 0; i < started; ++i)
            {
                auto& b = *bots[static_cast<size_t>(i)];
                auto& c = com[static_cast<size_t>(i)];
                if (!b.connected() || !b.character()) continue;
                if (c.friendsAsked < friendGoal && now >= c.nextFriend)
                {
                    ++c.friendsAsked; // two a second (a quick player) until the list is full
                    b.sendAction(net::ActionKind::FriendAdd, {}, {bots[static_cast<size_t>((i + c.friendsAsked) % count)]->config().name});
                    c.nextFriend = now + 0.5;
                }
                if (now >= c.nextWho)
                {
                    c.nextWho = now + 15.0 + unit(rng) * 15.0;
                    b.sendAction(net::ActionKind::WhoQuery, {}, {"", ""});
                    ++whoAsked;
                }
                if (now >= c.nextMail)
                {
                    c.nextMail = now + 10.0 + unit(rng) * 10.0;
                    net::MailSend m;
                    m.to = bots[static_cast<size_t>(static_cast<int>(unit(rng) * static_cast<float>(count)) % count)]->config().name;
                    m.subject = "Load test";
                    m.body = std::format("{} at {:.0f}s", b.config().name, now);
                    b.sendMail(std::move(m));
                    ++lettersSent;
                }
            }

        if (market)
        {
            for (int i = 0; i < started; ++i)
            {
                auto& b = *bots[static_cast<size_t>(i)];
                auto& m = mkt[static_cast<size_t>(i)];
                if (!b.connected() || !b.character() || !b.haveInventory()) continue;
                const auto ask = [&](MarketAsk kind, u32 id)
                { marketPending.push_back({static_cast<size_t>(i), &b, id, kind, -1, now}); };
                if (now >= m.nextSearch)
                {
                    m.nextSearch = now + 3.0 + unit(rng) * 3.0;
                    const char* q = kQueries[static_cast<size_t>(unit(rng) * std::size(kQueries)) % std::size(kQueries)];
                    const int page = unit(rng) < 0.7f ? 0 : 1 + static_cast<int>(unit(rng) * 3.0f);
                    const int sort = static_cast<int>(unit(rng) * 3.0f) % 3;
                    ask(MarketAsk::Search, b.sendAction(net::ActionKind::MarketSearch, {0, page, sort}, {q}));
                    ++searchesSent;
                }
                if (now >= m.nextList)
                {
                    m.nextList = now + 15.0 + unit(rng) * 15.0;
                    std::vector<int> full;
                    for (int s = 0; s < kInventorySlots; ++s)
                        if (std::holds_alternative<ItemStack>(b.inventory().at(s))) full.push_back(s);
                    if (!full.empty())
                    {
                        const int s = full[static_cast<size_t>(unit(rng) * static_cast<float>(full.size())) % full.size()];
                        const u32 have = std::get<ItemStack>(b.inventory().at(s)).count;
                        const int n = static_cast<int>(std::min<u32>(have, 1 + static_cast<u32>(unit(rng) * 5.0f)));
                        ask(MarketAsk::List, b.sendAction(net::ActionKind::MarketList, {0, s, n, 5 + static_cast<int>(unit(rng) * 295.0f), 1}));
                    }
                }
                if (now >= m.nextBuy)
                {
                    m.nextBuy = now + 8.0 + unit(rng) * 8.0;
                    if (b.market() && b.market()->view == 1)
                    {
                        std::vector<const net::MarketRow*> rows;
                        for (const auto& r : b.market()->rows)
                            if (!r.mine && r.where.empty() && r.price <= b.gold()) rows.push_back(&r);
                        if (!rows.empty())
                        {
                            const auto* r = rows[static_cast<size_t>(unit(rng) * static_cast<float>(rows.size())) % rows.size()];
                            ask(MarketAsk::Buy, b.sendAction(net::ActionKind::MarketBuy, {0, static_cast<i32>(r->id), static_cast<i32>(r->price)}));
                        }
                    }
                }
            }
            // The race: the first Broker row some bot sees, bought by 16 others in the same frame.
            if (now >= nextRace && started == count)
            {
                nextRace = now + 20.0;
                const net::MarketRow* target = nullptr;
                for (int i = 0; i < count && !target; ++i)
                {
                    const auto& b = *bots[static_cast<size_t>(i)];
                    if (b.connected() && b.market() && b.market()->view == 1)
                        for (const auto& r : b.market()->rows)
                            if (r.where.empty() && r.price <= 4000)
                            {
                                target = &r;
                                break;
                            }
                }
                if (target)
                {
                    const net::MarketRow row = *target;
                    const int race = static_cast<int>(raceWins.size());
                    raceWins.push_back(0);
                    int racers = 0;
                    const int from = static_cast<int>(unit(rng) * static_cast<float>(count)) % count;
                    for (int k = 0; k < count && racers < 16; ++k)
                    {
                        auto& b = *bots[static_cast<size_t>((from + k) % count)];
                        if (!b.connected() || b.config().name == row.seller || b.gold() < row.price) continue;
                        const u32 id = b.sendAction(net::ActionKind::MarketBuy, {0, static_cast<i32>(row.id), static_cast<i32>(row.price)});
                        marketPending.push_back({static_cast<size_t>((from + k) % count), &b, id, MarketAsk::Race, race, now});
                        ++racers;
                    }
                }
            }
            // Answers.
            std::erase_if(marketPending, [&](const MarketPending& q)
            {
                const auto& b = *bots[q.bot];
                if (&b != q.client || now - q.at > 30.0) return true; // reconnected, or never answered
                const auto r = b.result(q.id);
                if (!r) return false;
                if (r->ok)
                {
                    if (q.ask == MarketAsk::Search) ++searchesOk;
                    else if (q.ask == MarketAsk::List) ++listed;
                    else if (q.ask == MarketAsk::Buy) ++bought;
                    else ++raceWins[static_cast<size_t>(q.race)];
                }
                else if (r->message == "You're sending those too fast: wait a moment") ++slowed;
                else if (q.ask == MarketAsk::Race && r->message == "Already sold") ++raceLost;
                else ++marketRefused;
                return true;
            });
        }

        if (reconnect)
            for (int i = 0; i < started; ++i)
            {
                auto& slot = bots[static_cast<size_t>(i)];
                const auto state = slot->state();
                const size_t k = static_cast<size_t>(i);
                if (state == net::ConnectionState::Connected)
                {
                    lostAt[k] = -1.0; // back: the next loss counts again
                    if (expect[k] && !expect[k]->checked && slot->character() && slot->haveInventory())
                    {
                        expect[k]->checked = true;
                        ++reconnected;
                        const bool same = slot->character()->level == expect[k]->level && slot->gold() == expect[k]->gold &&
                            itemTotal(slot->inventory()) == expect[k]->items;
                        if (same) ++kept;
                        else
                        {
                            ++lostProgress;
                            std::fprintf(stderr, "%s: level %d->%d gold %llu->%llu items %u->%u\n", slot->config().name.c_str(), expect[k]->level,
                                slot->character()->level, static_cast<unsigned long long>(expect[k]->gold),
                                static_cast<unsigned long long>(slot->gold()), expect[k]->items, itemTotal(slot->inventory()));
                        }
                    }
                    continue;
                }
                if (state != net::ConnectionState::Disconnected && state != net::ConnectionState::Failed) continue;
                if (lostAt[k] < 0.0)
                {
                    lostAt[k] = now;
                    ++drops[k];
                    if (slot->character() && slot->haveInventory() && !expect[k])
                        expect[k] = Expect{slot->character()->level, slot->gold(), itemTotal(slot->inventory()), false};
                }
                if (now - lostAt[k] < 3.0) continue; // give the server time to come back
                const auto s = slot->stats();
                retired.casts += s.casts;
                retired.hides += s.hides;
                retired.hitsDealt += s.hitsDealt;
                retired.deaths += s.deaths;
                slot->stop();
                slot = std::make_unique<sim::BotClient>(slot->config());
                loginCounted[k] = false;
                if (!slot->start()) std::fprintf(stderr, "bot %d failed to restart\n", i + 1);
                lostAt[k] = now; // retry in 3 s if the server isn't up yet
            }

        if (now - lastReport >= 10.0)
        {
            lastReport = now;
            int connected = 0;
            size_t known = 0;
            for (const auto& b : bots)
            {
                connected += b->connected() ? 1 : 0;
                known += b->knownEntities();
            }
            std::printf("[%5.0fs] %d/%d connected, avg %.1f entities in view, harness frame max %.1f ms\n", now, connected, count,
                connected ? static_cast<double>(known) / connected : 0.0, frameMaxMs);
            std::fflush(stdout);
            frameMaxMs = 0.0;
        }
        frameMaxMs = std::max(frameMaxMs, secondsSince(frameStart) * 1000.0);
        // ~250 Hz service loop: input is produced on a 60 Hz clock inside each bot.
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }

    // Collect stats before disconnecting (wire totals live in each bot's ENet host).
    sim::BotStats total;
    int connected = 0, failed = 0;
    double down = 0, up = 0, seconds_ = 0;
    size_t maxKnown = 0;
    for (auto& b : bots)
    {
        const auto s = b->stats();
        if (b->connected()) ++connected;
        else ++failed;
        if (s.connectedSeconds > 1.0)
        {
            down += (static_cast<double>(s.wireReceived) + 28.0 * static_cast<double>(s.datagramsReceived)) / 1024.0 / s.connectedSeconds;
            up += (static_cast<double>(s.wireSent) + 28.0 * static_cast<double>(s.datagramsSent)) / 1024.0 / s.connectedSeconds;
            seconds_ += s.connectedSeconds;
        }
        total.snapshots += s.snapshots;
        total.entityUpdates += s.entityUpdates;
        total.spawns += s.spawns;
        total.generateTokens += s.generateTokens;
        total.hashInfos += s.hashInfos;
        total.chunkDatas += s.chunkDatas;
        total.badChunks += s.badChunks;
        total.unloadedColumns += s.unloadedColumns;
        total.corrections += s.corrections;
        total.commands += s.commands;
        total.distanceWalked += s.distanceWalked;
        total.gathersStarted += s.gathersStarted;
        total.gathersDone += s.gathersDone;
        total.gathersCancelled += s.gathersCancelled;
        total.blockUpdates += s.blockUpdates;
        total.actionFailures += s.actionFailures;
        total.casts += s.casts;
        total.hides += s.hides;
        total.castsRejected += s.castsRejected;
        total.hitsDealt += s.hitsDealt;
        total.hitsTaken += s.hitsTaken;
        total.deaths += s.deaths;
        maxKnown = std::max(maxKnown, s.maxKnown);
    }
    std::set<u32> instances;
    int inDungeons = 0;
    for (auto& b : bots)
        if (b->realm() != 0)
        {
            ++inDungeons;
            instances.insert(b->realm());
        }
    std::string communityLine;
    if (community)
    {
        size_t friendsHeld = 0, roster = 0, letters = 0;
        long long rosters = 0, lists = 0, mailboxes = 0, whos = 0;
        for (auto& b : bots)
        {
            friendsHeld += b->friends().friends.size();
            roster = std::max(roster, b->company().members.size());
            letters += b->mail().letters.size();
            rosters += b->companyStates();
            lists += b->friendsStates();
            mailboxes += b->mailStates();
            whos += b->whoLists();
        }
        const double nb = static_cast<double>(std::max<size_t>(1, bots.size()));
        communityLine = std::format("community: {:.1f} friends per bot, a company of {}, {} /who asked ({} answered), {} letters sent ({} in mailboxes) | "
                                    "received per bot: {:.1f} rosters, {:.1f} friend lists, {:.1f} mailboxes\n",
            static_cast<double>(friendsHeld) / nb, roster, whoAsked, whos, lettersSent, letters, static_cast<double>(rosters) / nb,
            static_cast<double>(lists) / nb, static_cast<double>(mailboxes) / nb);
    }
    std::string marketLine;
    if (market)
    {
        long long states = 0;
        for (auto& b : bots) states += b->marketStates();
        const auto won = std::count_if(raceWins.begin(), raceWins.end(), [](int w)
        { return w == 1; });
        const auto doubled = std::count_if(raceWins.begin(), raceWins.end(), [](int w)
        { return w > 1; });
        marketLine = std::format("market: {} searches ({} answered, {} market windows received), {} listed, {} bought, "
                                 "{} slowed down, {} other refusals | races: {} ({} won once, {} lost to the winner)\n",
            searchesSent, searchesOk, states, listed, bought, slowed, marketRefused, raceWins.size(), won, raceLost);
        marketLine += std::format("{} market races: {} races, {} sold twice (target 0, and at least one race)\n",
            doubled == 0 && !raceWins.empty() ? "PASS" : "FAIL", raceWins.size(), doubled);
    }
    for (auto& b : bots) b->stop();
    total.casts += retired.casts;
    total.hides += retired.hides;
    total.hitsDealt += retired.hitsDealt;
    total.deaths += retired.deaths;

    const double n = std::max(1, connected);
    const std::string report = std::format(
        "BlockQuest bots summary\n"
        "bots {} connected at the end, {} not connected | avg session {:.0f} s\n"
        "per bot (whole session incl. join burst): down {:.2f} KB/s, up {:.2f} KB/s (wire + UDP/IP headers)\n"
        "snapshots/s per bot {:.1f} | entity updates per snapshot {:.1f} | max entities in view {} | spawns {}\n"
        "chunk stream: {} generate tokens, {} hash infos, {} chunk datas ({} bad), {} columns unloaded\n"
        "walked {:.0f} m total ({:.1f} m/bot), {} input commands, {} server corrections\n"
        "gathering: {} started, {} done, {} cancelled, {} failed actions | {} block updates received\n"
        "combat: {} casts ({} rejected), {} hits dealt, {} hits taken, {} deaths, {} hides (Rogues)\n"
        "dungeons: {} bots in {} instances at the end\n"
        "social: {} parties, {} chat lines sent, {} trades completed\n",
        connected, failed, seconds_ / n, down / n, up / n,
        seconds_ > 0 ? static_cast<double>(total.snapshots) / seconds_ : 0.0,
        total.snapshots ? static_cast<double>(total.entityUpdates) / static_cast<double>(total.snapshots) : 0.0, maxKnown,
        total.spawns, total.generateTokens, total.hashInfos, total.chunkDatas, total.badChunks, total.unloadedColumns,
        total.distanceWalked, total.distanceWalked / n, total.commands, total.corrections, total.gathersStarted, total.gathersDone,
        total.gathersCancelled, total.actionFailures, total.blockUpdates, total.casts, total.castsRejected, total.hitsDealt,
        total.hitsTaken, total.deaths, total.hides, inDungeons, instances.size(), partiesFormed, chatsSent, tradesDone);
    std::string full = report + communityLine + marketLine;
    // Stage 16 milestone 13. From starting to connect: "lobby" once the token was checked with the
    // Master Server, "in the world" at the welcome.
    full += std::format("logins: {} of {} bots got in | in the world after {}\n", welcomes.size(), count, spreadMs(welcomes));
    if (!welcomesAgain.empty()) full += std::format("logins again: {} | in the world after {}\n", welcomesAgain.size(), spreadMs(welcomesAgain));
    if (!masterUrl.empty())
    {
        full += std::format("Master Server: signed in in {} | token checked, in the character lobby after {}\n", spreadMs(signIns), spreadMs(lobbies));
        if (!lobbiesAgain.empty()) full += std::format("Master Server, again: in the character lobby after {}\n", spreadMs(lobbiesAgain));
        const bool ok = static_cast<int>(lobbies.size()) == count && failed == 0;
        full += std::format("{} Master Server logins: {} of {} bots signed in and played, {} not connected at the end (target 0)\n", ok ? "PASS" : "FAIL",
            lobbies.size(), count, failed);
        for (auto& b : bots)
            if (b->rejection()) std::fprintf(stderr, "%s: %s\n", b->config().name.c_str(), b->rejection()->message.c_str());
    }
    if (reconnect)
    {
        const bool ok = reconnected > 0 && lostProgress == 0;
        full += std::format("{} persistence: {} bots came back after the restart, {} kept level, gold and items, {} did not\n",
            ok ? "PASS" : "FAIL", reconnected, kept, lostProgress);
        const int extra = static_cast<int>(std::count_if(drops.begin(), drops.end(), [](int d)
        { return d > 1; }));
        full += std::format("{} connections: {} bot(s) lost the server more than once (only the planned restart is expected)\n",
            extra == 0 ? "PASS" : "FAIL", extra);
    }
    std::printf("%s", full.c_str());
    if (auto path = cli.get("summary-out")) std::ofstream(*path) << full;
    return failed > 0 ? 2 : 0;
}
