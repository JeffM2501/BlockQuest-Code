// GameServer, Stage 11: bounty boards (docs/QUESTS.md#bounty-contracts). A board is a block that
// gives bounty contracts (quests with "bounty": true). Each rotation (game.json "bounties", by
// default one game day of real time) a board posts a few of its contracts, spread over their
// levels and picked from the world seed, the rotation and where the board stands, so every
// player sees the same ones there and a restart changes nothing. A contract can be done once a
// rotation; the quest log keeps which rotation it was last done in.
#include "bq/sim/GameServer.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace bq::sim
{

namespace
{
u64 mix(u64 x)
{ // splitmix64
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}
} // namespace

u64 GameServer::bountyRotation() const
{
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const double period = m_content.config.bounties.rotationMinutes * 60.0;
    return static_cast<u64>(std::floor(static_cast<double>(seconds) / period)) + m_bountyShift;
}

std::vector<const QuestDef*> GameServer::postedContracts(const std::string& block, const glm::ivec3& cell) const
{
    std::vector<const QuestDef*> all;
    for (const QuestDef* q : m_content.quests.givenBy(QuestSourceKind::Block, block))
        if (q->bounty) all.push_back(q);
    if (all.empty()) return all;
    std::sort(all.begin(), all.end(), [](const QuestDef* a, const QuestDef* b)
    { return a->level != b->level ? a->level < b->level : a->id < b->id; });
    const auto& cfg = m_content.config.bounties;
    u64 h = mix(m_cfg.host.worldSeed ^ mix(bountyRotation()));
    h = mix(h ^ static_cast<u64>(static_cast<u32>(cell.x)));
    h = mix(h ^ static_cast<u64>(static_cast<u32>(cell.y)) << 16);
    h = mix(h ^ static_cast<u64>(static_cast<u32>(cell.z)) << 32);
    const size_t span = static_cast<size_t>(cfg.maxPosted - cfg.minPosted + 1);
    const size_t n = std::min(all.size(), static_cast<size_t>(cfg.minPosted) + static_cast<size_t>(h % span));
    // One from each of n bands of levels, so a board has something for low and high levels alike.
    std::vector<const QuestDef*> posted;
    for (size_t i = 0; i < n; ++i)
    {
        const size_t from = i * all.size() / n, to = (i + 1) * all.size() / n;
        h = mix(h + i);
        posted.push_back(all[from + static_cast<size_t>(h % (to - from))]);
    }
    return posted;
}

std::string GameServer::contractBlocker(const Player& p, const QuestDef& q) const
{
    if (!q.bounty) return {};
    const auto& o = p.quests.offer;
    if (o.source != QuestSourceKind::Block) return "Take contracts from a bounty board";
    const auto posted = postedContracts(o.id, o.cell);
    if (std::find(posted.begin(), posted.end(), &q) == posted.end()) return "That contract isn't posted here now";
    if (p.quests.log.contractDone(q.id, bountyRotation())) return "You've done that contract. New ones are posted every day";
    return {};
}

} // namespace bq::sim
