// GameServer, Stage 11: service posts and shifts (docs/TOWNS.md#shifts-and-routines). Every
// merchant, trainer, banker, innkeeper, priest and Caravan Master post in a town that has its
// townsfolk has two staff: one on the day shift, one on the night shift. At a shift change the
// incoming one walks to the post; once there it takes over (the vendor's stock, the Caravan
// Master's role, any open window closes) and the outgoing one walks off to the tavern or home, so
// a post is never empty. Off duty, staff refuse every service.
#include "bq/sim/GameServer.h"

#include "bq/core/Log.h"
#include "bq/net/QuestMessages.h"
#include "bq/worldgen/TownPlanner.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace bq::sim
{

namespace
{

constexpr float kAtPost = 1.6f; // close enough to take over

float flatDistance(const glm::vec3& a, const glm::vec3& b)
{
    const float dx = a.x - b.x, dz = a.z - b.z;
    return std::sqrt(dx * dx + dz * dz);
}

u64 townKey(i32 x, i32 z) { return (static_cast<u64>(static_cast<u32>(x)) << 32) | static_cast<u32>(z); }

} // namespace

int GameServer::shiftAt(double hour) const
{
    const auto& s = m_content.config.shifts;
    return inHours(hour, s.dayStart, s.nightStart) ? 0 : 1;
}

net::NetId GameServer::addServicePost(const glm::vec3& pos, float yaw, const CreatureDef& def, const std::string& vendor, bool caravan)
{
    if (!m_cfg.townFolk || !m_generator || def.guard) return 0;
    const TownPlanner& planner = m_generator->placer().towns();
    if (!planner.enabled()) return 0;
    const i32 x = floorToInt(pos.x), z = floorToInt(pos.z);
    u64 key = 0;
    for (const auto& plan : planner.plansTouching(x, z, x, z))
        if (plan && plan->site.def && x >= plan->site.minX() && x <= plan->site.maxX() && z >= plan->site.minZ() && z <= plan->site.maxZ())
            key = townKey(plan->site.regionX, plan->site.regionZ);
    const auto lit = key ? m_townLife.find(key) : m_townLife.end();
    if (lit == m_townLife.end() || lit->second->empty()) return 0; // no townsfolk here: one NPC, always on duty
    const TownLife& life = *lit->second;

    ServicePost post;
    post.town = key;
    post.def = &def;
    post.vendor = vendor;
    post.caravan = caravan;
    post.pos = pos;
    post.yaw = yaw;
    post.onDuty = shiftAt(hourOfDay());
    const int index = static_cast<int>(m_posts.size());
    for (int s = 0; s < 2; ++s)
    {
        const bool on = s == post.onDuty;
        // Off duty: start at home (its routine sends it on to the tavern if it's that time).
        const int home = static_cast<int>(rollCount(0, static_cast<u32>(life.nodes.size()) - 1));
        net::NetId id = 0;
        FolkWalker* w = spawnFolk(key, def.id, on ? pos : life.nodes[static_cast<size_t>(home)].pos, -1, &id);
        if (!w) continue;
        w->post = index;
        w->home = home;
        w->routine = on ? FolkWalker::Routine::Post : FolkWalker::Routine::Home;
        w->atRest = true;
        w->waitUntil = 0.0;
        if (on)
            if (Combatant* c = combatantOf(id)) c->yaw = yaw;
        post.staff[s] = id;
        m_staffPost[id] = index;
    }
    const net::NetId duty = post.staff[post.onDuty];
    if (!duty) return 0;
    if (const VendorDef* v = vendor.empty() ? nullptr : m_content.items.vendor(vendor))
    {
        VendorNpc n{vendor, {}, m_now};
        for (const auto& e : v->sells) n.stock.push_back(e.stock);
        m_vendors[duty] = std::move(n);
    }
    m_posts.push_back(std::move(post));
    return duty;
}

void GameServer::tickShifts(double now)
{
    const int want = shiftAt(hourOfDay());
    for (size_t i = 0; i < m_posts.size(); ++i)
    {
        ServicePost& post = m_posts[i];
        if (post.incoming < 0)
        {
            if (want == post.onDuty || !post.staff[want]) continue;
            post.incoming = want; // its routine (tickFolk) walks it to the post
            post.handoverSince = now;
        }
        if (want == post.onDuty)
        { // the clock went back before the handover: stay as it was
            post.incoming = -1;
            continue;
        }
        const net::NetId inId = post.staff[post.incoming];
        const entt::entity e = entityOf(inId);
        Combatant* in = e != entt::null && m_reg.valid(e) ? m_reg.try_get<Combatant>(e) : nullptr;
        Creature* cr = in ? m_reg.try_get<Creature>(e) : nullptr;
        if (!in || !cr) continue;
        if (flatDistance(in->position, post.pos) > kAtPost)
        {
            if (now - post.handoverSince < m_content.config.shifts.handoverLimitSeconds) continue;
            // Too long on the way: put it at the post (a post is never left empty for long).
            cr->body = {};
            cr->body.position = post.pos + glm::vec3(0.0f, 0.2f, 0.0f);
            cr->settled = false;
            cr->path.clear();
            in->position = cr->body.position;
            if (FolkWalker* w = m_reg.try_get<FolkWalker>(e))
            {
                w->route.clear();
                w->walking = false;
                w->atRest = true;
            }
        }

        // The handover.
        const net::NetId old = post.staff[post.onDuty];
        if (auto v = m_vendors.find(old); v != m_vendors.end())
        {
            VendorNpc moved = std::move(v->second);
            m_vendors.erase(v);
            m_vendors[inId] = std::move(moved);
        }
        if (post.caravan)
        {
            if (auto c = m_caravanMasters.find(old); c != m_caravanMasters.end())
            {
                const auto region = c->second;
                m_caravanMasters.erase(c);
                m_caravanMasters[inId] = region;
            }
            for (auto& [_, id] : m_caravanTowns)
                if (id == old) id = inId;
        }
        for (auto& [_, p] : m_players)
        {
            bool closed = false;
            if (p.vendorOpen == old)
            {
                p.vendorOpen = 0;
                sendVendorStock(p, 0);
                closed = true;
            }
            if (p.bankOpen == old)
            {
                closeBank(p);
                closed = true;
            }
            if (p.caravanOpen == old)
            {
                p.caravanOpen = 0;
                sendCaravanState(p);
                closed = true;
            }
            if (p.quests.offer.open && p.quests.offer.entity == old)
            {
                p.quests.offer.open = false;
                m_host.send(p.clientId, net::Channel::Control, net::encode(net::QuestOffer{}), true); // closes the dialog
                closed = true;
            }
            if (p.dialogue.open && p.dialogue.npc == old)
            {
                closeDialogue(p);
                closed = true;
            }
            if (closed) message(p, std::format("The {} hands over to the {} shift.", post.def->name, post.incoming == 0 ? "day" : "night"));
        }
        if (Combatant* c = combatantOf(inId)) c->yaw = post.yaw;
        BQ_LOG_DEBUG("server", "{} at {:.0f}, {:.0f}: the {} shift takes over", post.def->name, post.pos.x, post.pos.z, post.incoming == 0 ? "day" : "night");
        post.onDuty = post.incoming;
        post.incoming = -1;
    }
}

std::vector<GameServer::PostInfo> GameServer::servicePosts() const
{
    std::vector<PostInfo> out;
    for (const auto& post : m_posts)
    {
        PostInfo pi;
        if (auto it = m_townLife.find(post.town); it != m_townLife.end()) pi.town = it->second->name;
        pi.creature = post.def ? post.def->id : std::string();
        pi.vendor = post.vendor;
        pi.position = post.pos;
        pi.day = post.staff[0];
        pi.night = post.staff[1];
        pi.onDuty = post.staff[post.onDuty];
        pi.incoming = post.incoming >= 0 ? post.staff[post.incoming] : 0;
        out.push_back(std::move(pi));
    }
    return out;
}

} // namespace bq::sim
