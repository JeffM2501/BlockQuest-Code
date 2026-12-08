// Stage 5 dungeons on the client (docs/DUNGEONS.md): realm changes (rebuild the world locally from
// the seed), dungeon messages, creature yells and the Dev nav-path overlay. The portal countdown,
// boss frame and banner are the game UI (ui/DungeonScreens.cpp). Presentation only: the server runs
// the dungeon.
#include "ClientApp.h"

#include "bq/core/Log.h"

#include <imgui.h>

#include <glm/vec4.hpp>

#include <algorithm>
#include <cmath>

namespace bq::client
{

namespace
{

std::optional<ImVec2> project(const FrameView& view, const glm::vec3& p, ImVec2 ds)
{
    const glm::vec4 clip = view.viewProj * glm::vec4(p, 1.0f);
    if (clip.w <= 0.1f) return std::nullopt;
    return ImVec2{(clip.x / clip.w * 0.5f + 0.5f) * ds.x, (1.0f - (clip.y / clip.w * 0.5f + 0.5f)) * ds.y};
}

} // namespace

void ClientApp::enterRealm(const net::RealmChange& rc)
{
    BQ_LOG_INFO("client", "realm {} ({}{}), spawn ({:.1f}, {:.1f}, {:.1f})", rc.realm, rc.kind == net::RealmKind::Dungeon ? "dungeon " : "overworld",
        rc.dungeonId, rc.spawn.x, rc.spawn.y, rc.spawn.z);
    bool built = false;
    if (rc.kind == net::RealmKind::Dungeon)
        if (const DungeonDef* def = m_content.dungeons.find(rc.dungeonId))
        {
            m_renderer.clearMeshes();
            built = m_world->resetDungeon(*def, rc.seed);
        }
    if (!built) startWorld(rc.kind == net::RealmKind::Overworld ? rc.seed : m_world->seed());
    if (rc.kind == net::RealmKind::Dungeon && !built) toast("Couldn't build " + rc.dungeonId + " (content mismatch?)", true);

    m_player = {};
    m_player.position = rc.spawn;
    m_playerPrev = m_player;
    m_predictor.reset(m_player);
    m_remotes.clear();
    auto& g = m_game;
    g.realm = rc.realm;
    g.inDungeon = rc.kind == net::RealmKind::Dungeon;
    g.realmName = rc.name;
    g.dungeonId = g.inDungeon ? rc.dungeonId : std::string{};
    sfx("realm.enter");
    g.portal.reset();
    g.encounter.reset();
    g.yells.clear();
    g.debugPaths.clear();
    g.floats.clear();
    g.hitFlash.clear();
    g.statuses.clear();
    g.projectiles.clear();
    g.telegraphs.clear();
    g.remoteCasts.clear();
    g.softTarget = 0;
    g.currentTarget = 0;
    g.dps.clear();
    g.gather.reset();
    g.realmBanner = m_frameTime + 4.0;
    // Keep our own appearance; everyone else's comes again with their spawns.
    const net::NetId me = m_net.welcome() ? m_net.welcome()->entityId : 0;
    for (auto it = g.appearances.begin(); it != g.appearances.end();) it = it->first == me ? std::next(it) : g.appearances.erase(it);
}

bool ClientApp::handleDungeonMessage(net::MessageType type, const net::Packet& p)
{
    auto& g = m_game;
    switch (type)
    {
        case net::MessageType::PortalGroup:
            if (auto m = net::decodePortalGroup(p))
            {
                if (m->countdown < 0.0f) g.portal.reset();
                else
                {
                    g.portal = *m;
                    g.portalAt = m_frameTime;
                }
            }
            return true;
        case net::MessageType::EncounterState:
            if (auto m = net::decodeEncounterState(p))
            {
                const bool wasCleared = g.encounter && g.encounter->cleared;
                g.encounter = *m;
                if (m->cleared && !wasCleared) toast(g.realmName + " cleared! An exit portal opened where the boss fell.");
            }
            return true;
        case net::MessageType::CreatureYell:
            if (auto m = net::decodeCreatureYell(p))
            {
                g.yells.push_back({m->creature, m->text, m_frameTime + 5.0});
                while (g.yells.size() > 4) g.yells.pop_front();
                std::string who = "Someone";
                if (auto it = m_remotes.entities().find(m->creature); it != m_remotes.entities().end()) who = it->second.name;
                toast(who + ": " + m->text);
            }
            return true;
        case net::MessageType::DebugPath:
            if (auto m = net::decodeDebugPath(p)) g.debugPaths[m->creature] = {m->points, m_frameTime + 3.0};
            return true;
        default: return handleSocialMessage(type, p);
    }
}

void ClientApp::drawDungeonHud(const FrameView& view)
{
    if (!m_online) return;
    auto& g = m_game;
    const double now = m_frameTime;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 ds = ImGui::GetIO().DisplaySize;

    // Yells: over the creature's head when visible, else under the boss frame.
    std::erase_if(g.yells, [&](const auto& y)
    {
        return now > y.until;
    });
    float stackY = 112.0f;
    for (const auto& y : g.yells)
    {
        const auto it = m_remotes.entities().find(y.who);
        std::optional<ImVec2> at;
        if (it != m_remotes.entities().end())
            at = project(view, entityCentre(it->second) * 2.0f - it->second.current.position + glm::vec3(0.0f, 0.9f, 0.0f), ds);
        const ImVec2 ts = ImGui::CalcTextSize(y.text.c_str());
        ImVec2 pos = at ? ImVec2{at->x - ts.x * 0.5f, at->y - ts.y - 30.0f} : ImVec2{(ds.x - ts.x) * 0.5f, stackY};
        if (!at) stackY += ts.y + 10.0f;
        dl->AddRectFilled({pos.x - 8, pos.y - 4}, {pos.x + ts.x + 8, pos.y + ts.y + 4}, IM_COL32(20, 10, 30, 210), 5.0f);
        dl->AddText(pos, IM_COL32(255, 210, 120, 255), y.text.c_str());
    }

    // Dev overlay: creature nav paths (servers started with --debug-paths), toggled in the Debug window.
    if (m_debugNavPaths)
        for (auto it = g.debugPaths.begin(); it != g.debugPaths.end();)
        {
            if (now > it->second.until)
            {
                it = g.debugPaths.erase(it);
                continue;
            }
            std::optional<ImVec2> prev;
            if (auto e = m_remotes.entities().find(it->first); e != m_remotes.entities().end())
                prev = project(view, e->second.current.position + glm::vec3(0.0f, 0.1f, 0.0f), ds);
            for (const auto& pt : it->second.points)
            {
                const auto cur = project(view, pt + glm::vec3(0.0f, 0.1f, 0.0f), ds);
                if (prev && cur) dl->AddLine(*prev, *cur, IM_COL32(80, 230, 255, 200), 2.0f);
                if (cur) dl->AddCircleFilled(*cur, 3.0f, IM_COL32(80, 230, 255, 230));
                prev = cur;
            }
            ++it;
        }
}

} // namespace bq::client
