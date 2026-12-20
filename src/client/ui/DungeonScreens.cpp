// Dungeon screens in the game UI (Stage 6B): the portal countdown, the dungeon banner and its
// Leave button, and the boss frame. Creature yells stay over their heads in the world layer.
#include "ClientApp.h"

#include <glm/vec4.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace bq::client
{

void ClientApp::bindDungeonUi()
{
    if (ui::Node* r = m_ui.screen("dungeon"))
    {
        if (ui::Node* b = r->find("dg.leave")) b->onClick = [this]
        { sendAction(net::ActionKind::LeaveInstance); };
        // Stage 15: Heroic or normal, for a group of level 30s (docs/DUNGEONS.md#heroic).
        if (ui::Node* b = r->find("dg.portal.heroic")) b->onClick = [this]
        {
            if (m_game.portal) sendAction(net::ActionKind::PortalMode, {m_game.portal->heroic ? 0 : 1});
        };
    }
}

void ClientApp::updateDungeonUi(const FrameView&, double t)
{
    ui::Node* r = m_ui.screen("dungeon");
    if (!r) return;
    m_ui.show("dungeon", true);
    auto& g = m_game;
    const double now = m_frameTime > 0.0 ? m_frameTime : t;
    auto set = [&](const char* id, auto fn)
    {
        if (ui::Node* n = r->find(id)) fn(*n);
    };
    set("dg.portal", [&](ui::Node& n)
    {
        n.visible = g.portal.has_value();
    });
    if (g.portal)
    {
        const float left = std::max(0.0f, g.portal->countdown - static_cast<float>(now - g.portalAt));
        const int secs = static_cast<int>(std::ceil(left));
        set("dg.portal.text", [&](ui::Node& n)
        {
            const DungeonDef* d = m_content.dungeons.find(g.portal->dungeonId); // Stage 15: name its level
            const std::string level = g.portal->heroic ? std::string(" (Heroic, level 30)") : d ? std::format(" (level {})", d->level) :
                                                                                                  std::string();
            n.text = g.portal->exiting() ? std::format("Leaving {} in {}...   (step out of the exit area to stay)", g.portal->name, secs) : std::format("Entering {}{} in {}...   {} / {} in the waiting room (others can still step in)", g.portal->name, level, secs, g.portal->members, g.portal->maxMembers);
        });
    }
    set("dg.portal.heroic", [&](ui::Node& n)
    {
        n.visible = g.portal && !g.portal->exiting() && (g.portal->canHeroic || g.portal->heroic);
        n.enabled = g.portal && g.portal->canHeroic;
        n.text = g.portal && g.portal->heroic ? "Normal" : "Heroic";
    });
    set("dg.banner", [&](ui::Node& n)
    {
        n.visible = g.inDungeon && now < g.realmBanner;
        n.text = g.realmName;
        const u32 a = static_cast<u32>(255.0 * std::clamp(g.realmBanner - now, 0.0, 1.0));
        n.color = 0xE6DCFF00u | a;
    });
    set("dg.tag", [&](ui::Node& n)
    {
        n.visible = g.inDungeon;
    });
    set("dg.name", [&](ui::Node& n)
    {
        n.text = g.realmName;
    });
    set("dg.cleared", [&](ui::Node& n)
    {
        n.visible = g.encounter && g.encounter->cleared;
    });

    // Boss frame: once the encounter starts (or the boss is in view).
    bool boss = false;
    if (g.encounter && g.encounter->boss && !g.encounter->cleared)
    {
        const auto it = m_remotes.entities().find(g.encounter->boss);
        const bool inView = it != m_remotes.entities().end();
        boss = g.encounter->phase > 0 || inView;
        if (boss)
        {
            set("dg.boss.name", [&](ui::Node& n)
            {
                n.text = g.encounter->name;
            });
            set("dg.boss.phase", [&](ui::Node& n)
            {
                n.text = g.encounter->phase > 0 ? std::format("Phase {}", g.encounter->phase) : "";
            });
            set("dg.boss.sealed", [&](ui::Node& n)
            {
                n.visible = g.encounter->sealed;
            });
            set("dg.boss.health", [&](ui::Node& n)
            {
                const float frac = inView ? static_cast<float>(it->second.health) / 255.0f : 1.0f;
                n.value = frac;
                n.text = std::format("{}%", static_cast<int>(std::lround(frac * 100.0f)));
            });
        }
    }
    set("dg.boss", [&](ui::Node& n)
    {
        n.visible = boss;
    });
}

} // namespace bq::client
