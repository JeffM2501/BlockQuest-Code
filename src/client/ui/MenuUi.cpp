// The game menu (Esc with nothing open) and its Help window (Stage 17 milestone 3, docs/GAME_UI.md#the-game-menu):
// assets/ui/screens/gamemenu.json and help.json. The world goes on behind them.
#include "../ClientApp.h"

#include "UiHelpers.h"
#include "bq/sim/CombatState.h"

#include <format>

namespace bq::client
{

namespace
{

constexpr float kKeyWidth = 170.0f, kTextWidth = 350.0f;

struct HelpLine
{
    const char* key; // nullptr: `text` is a heading
    const char* text;
};

constexpr const char* kBarLine = "{bar}"; // the action bar's twelve, as its slots show them
constexpr HelpLine kHelp[] = {
    {nullptr, "Moving"},
    {"{key:forward}, {key:back}", "Forward and back"},
    {"{key:left}, {key:right}", "Turn; step sideways while the right button is held"},
    {"{key:jump}", "Jump"},
    {"{key:sprint}", "Sprint"},
    {"{key:dive}", "Dive, in water"},
    {"Right drag", "Look around and turn"},
    {"Left drag", "Look around without turning"},
    {"Both buttons", "Run forward"},
    {"Wheel, {key:camera}", "Camera distance; first or third person"},
    {nullptr, "Fighting"},
    {"{key:next_target}", "Next enemy"},
    {"Right click", "Attack an enemy"},
    {kBarLine, "The action bar"},
    {"{key:block}", "Hold to block"},
    {"{key:dodge}", "Dodge, the way you're moving"},
    {nullptr, "The world"},
    {"{key:interact}", "Talk, gather, open, use"},
    {"{key:pick_up}", "Pick up something you placed"},
    {"{key:stations}", "Place a crafting station"},
    {"{key:chat}", "Chat. /help there lists its commands"},
    {nullptr, "Windows"},
    {"{key:inventory}", "Inventory"},
    {"{key:character}", "Character"},
    {"{key:skills}", "Skills"},
    {"{key:actions}", "Actions and abilities"},
    {"{key:crafting}", "Crafting"},
    {"{key:quests}", "Quests"},
    {"{key:world_map}", "World map"},
    {"{key:minimap}", "The small map, shown or hidden"},
    {"{key:social}", "Social: who is on, and friends"},
    {"{key:company}", "Company"},
    {"Esc", "Close what is open, or this menu"},
};

} // namespace

// Esc with nothing else to close. The start screens have their own Quit and Back: there it is Settings.
void ClientApp::openGameMenu()
{
    if (isStartupMenu(m_flow))
    {
        openSettings();
        return;
    }
    m_showMenu = true;
    setMouseLook(false);
}

bool ClientApp::closeMenuWindow()
{
    if (m_showSettings) closeSettings(); // back to the menu, if it was opened there
    else if (m_showHelp) m_showHelp = false;
    else if (m_showMenu) m_showMenu = false;
    else return false;
    return true;
}

void ClientApp::leaveWorld()
{
    m_showMenu = m_showHelp = false;
    m_net.disconnect(net::DisconnectReason::ClientQuit); // back to Select Character (endOnlineSession)
}

void ClientApp::bindMenuUi()
{
    const auto click = [](ui::Node* screen, const char* id, std::function<void()> f)
    {
        if (ui::Node* b = screen ? screen->find(id) : nullptr) b->onClick = std::move(f);
    };
    ui::Node* menu = m_ui.screen("gamemenu");
    for (const char* id : {"gamemenu.close", "gamemenu.resume"}) click(menu, id, [this]
    { m_showMenu = false; });
    click(menu, "gamemenu.settings", [this]
    { openSettings(); });
    click(menu, "gamemenu.help", [this]
    { m_showHelp = true; });
    click(menu, "gamemenu.characters", [this]
    { leaveWorld(); });
    click(menu, "gamemenu.quit", [this]
    { m_quitRequested = true; });
    ui::Node* help = m_ui.screen("help");
    for (const char* id : {"help.close", "help.done"}) click(help, id, [this]
    { m_showHelp = false; });
    if (ui::Node* body = help ? help->find("help.body") : nullptr) body->userText.clear();
}

void ClientApp::updateMenuUi()
{
    m_ui.show("help", m_showHelp && !m_showSettings);
    const bool menuShown = m_showMenu && !m_showSettings && !m_showHelp;
    m_ui.show("gamemenu", menuShown);
    if (ui::Node* r = menuShown ? m_ui.screen("gamemenu") : nullptr)
    {
        if (ui::Node* b = r->find("gamemenu.characters")) b->visible = m_online && m_startup.enabled;
        if (ui::Node* n = r->find("gamemenu.fight"))
        {
            n->visible = m_online && (m_game.self.state & net::kStateInCombat) != 0;
            n->text = std::format("You're in a fight. If you leave now, your character stays in the world for {:.0f} seconds and can still be hurt.", sim::kLeaveFightSeconds);
        }
    }
    ui::Node* r = m_showHelp ? m_ui.screen("help") : nullptr;
    ui::Node* body = r ? r->find("help.body") : nullptr;
    if (!body || !uih::changed(*body, std::to_string(m_keysVersion))) return;
    for (const HelpLine& l : kHelp)
    {
        if (!l.key)
        {
            body->add(uih::label(l.text, "heading"));
            continue;
        }
        auto row = uih::row(12);
        std::string key;
        if (l.key == kBarLine)
            for (const auto& k : m_barKeys) key += (key.empty() || k.empty() ? "" : " ") + k;
        else key = keyText(l.key);
        row->add(uih::wrapped(std::move(key), kKeyWidth));
        row->add(uih::wrapped(l.text, kTextWidth));
        body->add(std::move(row));
    }
}

} // namespace bq::client
