// ClientApp, Stage 6B: the game UI (docs/GAME_UI.md, ADR-0025). bq::ui::Ui holds the screens
// loaded from assets/ui; this file feeds it SDL input, keeps it in step with the game state every
// frame, hot-reloads it in Dev, and remembers where the player moved its windows. The screens'
// bindings live in ui/*.cpp. Dear ImGui stays for the F1 overlay and the Dev tools.
#include "ClientApp.h"

#include "GameText.h"
#include "bq/core/Clock.h"
#include "bq/core/FrameWatch.h"
#include "bq/core/Log.h"
#include "bq/sim/GameServer.h"
#include "bq/ui/SoftRaster.h"
#include "bq/worldgen/WorldPreview.h"
#include "ui/UiHelpers.h"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <set>
#include <tuple>
#include <sstream>
#include <thread>

namespace bq::client
{

namespace
{

std::filesystem::path layoutFile(const std::filesystem::path& cacheRoot) { return cacheRoot / "client" / "ui_layout.json"; }

ui::Key mapKey(SDL_Keycode k)
{
    switch (k)
    {
        case SDLK_RETURN:
        case SDLK_KP_ENTER: return ui::Key::Enter;
        case SDLK_ESCAPE: return ui::Key::Escape;
        case SDLK_TAB: return ui::Key::Tab;
        case SDLK_BACKSPACE: return ui::Key::Backspace;
        case SDLK_DELETE: return ui::Key::Delete;
        case SDLK_LEFT: return ui::Key::Left;
        case SDLK_RIGHT: return ui::Key::Right;
        case SDLK_UP: return ui::Key::Up;
        case SDLK_DOWN: return ui::Key::Down;
        case SDLK_HOME: return ui::Key::Home;
        case SDLK_END: return ui::Key::End;
        case SDLK_A: return ui::Key::A;
        case SDLK_C: return ui::Key::C;
        case SDLK_V: return ui::Key::V;
        case SDLK_X: return ui::Key::X;
        default: return ui::Key::None;
    }
}

} // namespace

void ClientApp::initGameUi()
{
    m_ui.getClipboard = []
    {
        char* t = SDL_GetClipboardText();
        std::string s = t ? t : "";
        SDL_free(t);
        return s;
    };
    m_ui.setClipboard = [](const std::string& s)
    { SDL_SetClipboardText(s.c_str()); };
    std::string err;
    keysChanged(); // the screens name the player's own keys from the start
    m_uiReady = m_ui.load(m_assets.vfs, &err);
    if (!m_uiReady)
    {
        BQ_LOG_ERROR("ui", "game UI failed to load: {} (no screens; the F3 Debug window still works)", err);
        return;
    }
    // Where the player left the windows last time.
    if (std::ifstream f(layoutFile(m_assets.paths.cacheRoot)); f)
    {
        const auto j = nlohmann::json::parse(f, nullptr, false);
        if (j.is_object())
        {
            std::map<std::string, glm::vec2> pos;
            // Keep the object alive: items() only refers to it, and a temporary from value() would
            // die before the loop body runs (crashed Debug builds).
            const auto windows = j.value("windows", nlohmann::json::object());
            for (const auto& [k, v] : windows.items())
                if (v.is_array() && v.size() == 2) pos[k] = {v[0].get<float>(), v[1].get<float>()};
            m_ui.setWindowPositions(pos);
            m_map.shown = j.value("minimap", true);
            m_map.zoom = j.value("minimap_zoom", 0);
            m_worldMap.zoom = j.value("worldmap_zoom", 1);
            m_worldMap.pins.clear();
            if (const auto pins = j.value("map_pins", nlohmann::json::object()); pins.contains(m_playerName) && pins[m_playerName].is_array())
                for (const auto& p : pins[m_playerName])
                    if (p.is_array() && p.size() == 2 && p[0].is_number() && p[1].is_number()) m_worldMap.pins.push_back({p[0].get<float>(), p[1].get<float>()});
            m_game.trackedQuest.clear();
            if (const auto tr = j.value("tracked_quests", nlohmann::json::object()); tr.contains(m_playerName) && tr[m_playerName].is_string())
                m_game.trackedQuest = tr[m_playerName].get<std::string>();
        }
    }
    loadHints();
    bindGameUi();
#if defined(BQ_DEV)
    m_uiWatch = std::make_unique<vfs::FileWatcher>(m_assets.vfs);
    m_uiWatch->watchDirectory("assets:/ui", ".json");
    m_uiWatch->watchDirectory("assets:/ui/images", ".png");
    m_uiWatch->startBackground();
#endif
    BQ_LOG_INFO("ui", "game UI loaded");
}

void ClientApp::saveUiLayout()
{
    // Benchmarks, screenshots and test runs with their own --settings leave the player's files alone.
    if (!m_uiReady || m_settingsFile.empty() || m_cli.has("settings")) return;
    nlohmann::json j;
    for (const auto& [k, v] : m_ui.windowPositions()) j["windows"][k] = {v.x, v.y};
    j["minimap"] = m_map.shown;
    j["minimap_zoom"] = m_map.zoom;
    j["worldmap_zoom"] = m_worldMap.zoom;
    const auto path = layoutFile(m_assets.paths.cacheRoot);
    // World map pins are per character: keep the other characters' pins from the file.
    nlohmann::json pins = nlohmann::json::object();
    if (std::ifstream f(path); f)
        if (const auto old = nlohmann::json::parse(f, nullptr, false); old.is_object() && old.contains("map_pins") && old["map_pins"].is_object())
            pins = old["map_pins"];
    if (m_worldMap.pins.empty()) pins.erase(m_playerName);
    else
    {
        auto& mine = pins[m_playerName] = nlohmann::json::array();
        for (const auto& p : m_worldMap.pins) mine.push_back({p.x, p.z});
    }
    if (!pins.empty()) j["map_pins"] = pins;
    nlohmann::json tracked = nlohmann::json::object();
    if (std::ifstream f(path); f)
        if (const auto old = nlohmann::json::parse(f, nullptr, false); old.is_object() && old.contains("tracked_quests") && old["tracked_quests"].is_object())
            tracked = old["tracked_quests"];
    if (m_game.trackedQuest.empty()) tracked.erase(m_playerName);
    else tracked[m_playerName] = m_game.trackedQuest;
    if (!tracked.empty()) j["tracked_quests"] = tracked;
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream(path) << j.dump(2);
}

bool ClientApp::uiWantsMouse() const
{
    return (m_imguiReady && ImGui::GetIO().WantCaptureMouse) || (m_uiReady && m_ui.wantsMouse());
}

bool ClientApp::uiWantsText() const
{
    return (m_imguiReady && ImGui::GetIO().WantTextInput) || (m_uiReady && m_ui.wantsKeyboard());
}

bool ClientApp::routeUiEvent(const SDL_Event& ev)
{
    if (!m_uiReady || m_bench.active) return false;
    if (m_imguiReady && ImGui::GetIO().WantCaptureMouse && (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN || ev.type == SDL_EVENT_MOUSE_WHEEL))
        return false; // a Dev window is on top
    const float d = SDL_GetWindowPixelDensity(m_window);
    if (worldMapEvent(ev, d)) return true; // panning, zooming and pins on the world map
    switch (ev.type)
    {
        case SDL_EVENT_MOUSE_MOTION:
            if (m_mouseLook) return false;
            m_ui.mouseMove({ev.motion.x * d, ev.motion.y * d});
            return false; // the game still tracks the cursor
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        {
            if (m_mouseLook) return false;
            m_ui.mouseMove({ev.button.x * d, ev.button.y * d});
            if (ev.button.button != SDL_BUTTON_LEFT && ev.button.button != SDL_BUTTON_RIGHT) return false; // the others are keys
            return m_ui.mouseButton(ev.button.button == SDL_BUTTON_LEFT ? 0 : 1, true);
        }
        case SDL_EVENT_MOUSE_BUTTON_UP:
        {
            if (ev.button.button != SDL_BUTTON_LEFT && ev.button.button != SDL_BUTTON_RIGHT) return false;
            const bool used = m_ui.mouseButton(ev.button.button == SDL_BUTTON_LEFT ? 0 : 1, false);
            return used && !m_mouseLook;
        }
        case SDL_EVENT_MOUSE_WHEEL:
            if (m_mouseLook) return false;
            return m_ui.mouseWheel(ev.wheel.y);
        case SDL_EVENT_KEY_DOWN:
        {
            if (!m_ui.wantsKeyboard()) return false;
            const SDL_Keymod mod = SDL_GetModState();
            m_ui.key({mapKey(ev.key.key), (mod & SDL_KMOD_SHIFT) != 0, (mod & SDL_KMOD_CTRL) != 0});
            return true;
        }
        case SDL_EVENT_KEY_UP: return m_ui.wantsKeyboard();
        case SDL_EVENT_TEXT_INPUT: return m_ui.text(ev.text.text);
        default: return false;
    }
}

void ClientApp::updateGameUi(const FrameView& view, double t)
{
    if (!m_uiReady) return;
#if defined(BQ_DEV)
    if (m_uiWatch && t >= m_nextUiPoll)
    {
        m_nextUiPoll = t + 0.5;
        if (!m_uiWatch->poll().empty())
        {
            std::string err;
            if (m_ui.load(m_assets.vfs, &err))
            {
                bindGameUi();
                BQ_LOG_INFO("ui", "game UI reloaded");
            }
            else
            {
                BQ_LOG_WARN("ui", "UI reload failed: {}", err);
                toast("UI reload failed: " + err, true);
            }
        }
    }
#endif
    int w = 0, h = 0;
    if (m_window) SDL_GetWindowSizeInPixels(m_window, &w, &h);
    if (w <= 0 || h <= 0)
    {
        w = 1600;
        h = 900;
    }
    // Scale with the window height (1080 p = 1.0), in quarter steps, unless the player chose one.
    const float autoScale = std::clamp(std::round(static_cast<float>(h) / 1080.0f * 4.0f) / 4.0f, 1.0f, 2.0f);
    const float chosen = m_uiScaleFlag > 0.0f ? m_uiScaleFlag : m_settings.choiceValue(Opt::UiScale);
    m_ui.setViewport({static_cast<float>(w), static_cast<float>(h)}, chosen > 0.0f ? chosen : autoScale);

    const bool live = m_online;
    for (const char* s : {"hud", "chat", "party"}) m_ui.show(s, live);
    if (live)
    {
        m_ui.show("login", false);
        m_ui.show("crash_notice", false);
        m_ui.show("update_notice", false);
        m_ui.show("server_select", false);
        m_ui.show("character_select", false);
        FrameWatch::step("ui: hud");
        updateHud(view, t);
        FrameWatch::step("ui: windows");
        updateInventoryUi();
        updateBankUi();
        updateVaultUi();
        updateCraftingUi();
        updateCharacterUi();
        FrameWatch::step("ui: party");
        updateDungeonUi(view, t);
        updateSocialUi(view, t);
        FrameWatch::step("ui: quests");
        updateQuestUi();
        updateHintUi(t);
        FrameWatch::step("ui: minimap");
        updateMinimap(t);
        FrameWatch::step("ui: world map");
        updateWorldMap(t);
        FrameWatch::step("ui: windows");
        updateTravelUi();
        updateArtificerUi();
        updateSocialWindow();
        updateMailWindow();
        updateBrokerUi();
        updateBazaarUi();
        updateConsignUi();
        updateCompanyUi();
        updateTownUi(t);
    }
    else
    {
        for (const char* s : {"minimap", "inventory", "crafting", "actions", "character", "class_picker", "respawn", "dungeon", "boss", "trade", "vendor", "bank",
                 "party_invite", "raid", "readycheck", "duel", "player", "menu", "quest", "dialogue", "loot", "grouploot", "quests", "quest_tracker", "hint", "worldmap", "travel", "artificer", "social", "mail", "company_charter", "company_invite", "company", "company_hall", "vault", "broker", "bazaar", "consign"})
            m_ui.show(s, false);
        m_hints.leave();
        updateStartupUi();
    }
    updateSettingsUi();
    updateMenuUi();
    FrameWatch::step("ui: layout");
    m_ui.layout();
    FrameWatch::step("ui: drawing");
    m_ui.draw(m_uiDraw, t);

    // Text input follows the game UI's focus (ImGui manages its own while a Dev field has it).
    const bool wantText = m_ui.wantsKeyboard();
    if (wantText != m_uiTextInput && m_window && !(m_imguiReady && ImGui::GetIO().WantTextInput))
    {
        if (wantText) SDL_StartTextInput(m_window);
        else SDL_StopTextInput(m_window);
        m_uiTextInput = wantText;
    }
}

void ClientApp::bindGameUi()
{
    bindHud();
    bindInventoryUi();
    bindBankUi();
    bindVaultUi();
    bindCraftingUi();
    bindCharacterUi();
    bindDungeonUi();
    bindSocialUi();
    bindQuestUi();
    bindHintUi();
    bindMinimap();
    bindWorldMap();
    bindTravelUi();
    bindArtificerUi();
    bindSocialWindow();
    bindMailWindow();
    bindBrokerUi();
    bindBazaarUi();
    bindConsignUi();
    bindCompanyUi();
    bindStartupUi();
    bindSettingsUi();
    bindMenuUi();
}

// The look of one inventory / bar slot: a colour swatch with the item's initials, the stack count,
// an upgrade badge, and its full description as the tooltip.
void ClientApp::fillSlot(ui::Node& slot, const SlotContent& c)
{
    const ItemDatabase& db = m_content.items;
    slot.color = 0;
    slot.icon.clear();
    slot.image.clear();
    slot.text.clear();
    slot.corner.clear();
    slot.badge.clear();
    std::string label;
    if (const auto* s = std::get_if<ItemStack>(&c))
    {
        if (const MaterialDef* m = db.material(s->variant)) slot.color = m->color;
        else if (const StackItemDef* d = db.item(s->item)) slot.color = d->color;
        label = db.displayName(s->item, s->variant);
        if (s->count > 1) slot.corner = std::to_string(s->count);
        if (const StackItemDef* d = db.item(s->item))
        {
            slot.icon = d->icon;
            slot.image = itemIcon(d->id);
        }
        else if (const PartDef* p = db.part(s->item)) // a part (its variant is the material)
        {
            slot.icon = p->icon;
            const MaterialDef* m = db.material(s->variant);
            const std::pair<const PartDef*, const MaterialDef*> one[] = {{p, m}};
            slot.image = modelIcon("part:" + s->item + ":" + s->variant, one);
            if (slot.image.empty()) slot.image = itemIcon("part_" + s->item, m ? (m->color | 0xFFu) : 0xFFFFFFFFu);
        }
    }
    else if (const auto* g = std::get_if<GearInstance>(&c))
    {
        if (!g->parts.empty())
            if (const MaterialDef* m = db.material(g->parts.front().material)) slot.color = m->color;
        const GearDef* gd = db.gear(g->gear);
        label = gd ? gd->name : g->gear;
        if (gd) slot.icon = gd->icon;
        std::vector<std::pair<const PartDef*, const MaterialDef*>> parts;
        std::string key = "gear:" + g->gear;
        for (const auto& p : g->parts)
        {
            parts.emplace_back(db.part(p.part), db.material(p.material));
            key += ":" + p.part + "=" + p.material;
        }
        slot.image = modelIcon(key, parts);
        if (g->upgrade > 0) slot.badge = "+" + std::to_string(g->upgrade);
        if (g->durability < kMaxDurability && m_content.config.durability.enabled) // Stage 9: worn gear shows how worn
            slot.corner = g->broken() ? std::string("Broken") : std::to_string(g->durability) + "%";
    }
    for (size_t i = 0; i < label.size() && slot.text.size() < 2; ++i)
        if (i == 0 || label[i - 1] == ' ') slot.text += label[i];
    if (slot.color) slot.color = (slot.color & 0xFFFFFF00u) | 0xFFu;
    const SlotContent copy = c;
    if (std::holds_alternative<std::monostate>(c)) slot.tooltipLines = nullptr;
    else slot.tooltipLines = [this, copy]
    { return describeSlot(copy); };
}

void ClientApp::openMenu(const std::string& title, MenuItems items)
{
    ui::Node* root = m_ui.screen("menu");
    ui::Node* box = root ? root->find("menu.box") : nullptr;
    if (!box || items.empty()) return;
    root->onClick = [this]
    { m_ui.show("menu", false); };
    box->clearChildren();
    if (!title.empty()) box->add(uih::label(title, "heading"));
    for (auto& [text, fn] : items)
    {
        auto b = uih::button(text, [this, f = fn]
        { m_ui.show("menu", false); if (f) f(); }, "menu_item");
        b->textAlign = ui::Align::Start;
        b->fillW = true;
        b->enabled = static_cast<bool>(fn);
        box->add(std::move(b));
    }
    float mx = 0.0f, my = 0.0f;
    if (m_window) SDL_GetMouseState(&mx, &my);
    const float d = m_window ? SDL_GetWindowPixelDensity(m_window) : 1.0f;
    box->offset = glm::vec2(mx, my) * d / m_ui.scale() + glm::vec2(4.0f, 4.0f);
    m_ui.show("menu", true);
}

// --ui-screenshot DIR: every screen drawn offline (no window, no GPU) with sample data, as PNGs.
int ClientApp::runUiScreenshots(const std::string& dir)
{
    std::filesystem::create_directories(dir);
    m_online = true; // the screens show their in-game state
    m_game.haveInventory = true;
    m_game.haveSelf = true;
    m_game.self.health = 140;
    m_game.self.maxHealth = 180;
    m_game.self.stamina = 70;
    m_game.self.maxStamina = 100;
    m_game.self.mana = 40;
    m_game.self.maxMana = 120;
    m_game.self.breath = 150; // the breath bar shows in the HUD shot
    net::CharacterState cs;
    cs.cls = ItemDatabase::hashId("fighter");
    cs.level = 7;
    cs.xp = 230;
    cs.xpToNext = 600;
    cs.gold = 1234;
    m_game.character = cs;
    for (const auto& s : sim::demoStarterKit()) m_game.inv.add(s, m_content.items);
    // Stage 10 skills: a few levels in, one recipe learned (the skills and crafting_parts shots).
    const SkillDatabase& sdb = m_content.skills;
    for (const auto& [id, level, extra] : std::vector<std::tuple<std::string, int, u64>>{{"mining", 4, 40}, {"woodcutting", 2, 12}, {"smithing", 3, 70}, {"carpentry", 5, 3}, {"alchemy", 1, 30}})
        m_game.skills.set(id, sdb.xpForLevel(level) + extra);
    m_game.recipes = {"brew_mana"};
    m_game.reputation = {{"townsfolk", 820}, {"bounty_hunters_guild", 1960}, {"thieves_guild", -1400}, {"temple", 640}, {"mages_guild", -300}}; // Stage 11: the reputation shot (Stage 12: guilds)
    // Gear worn and carried, so the slots show their model pictures (Stage 7).
    auto gear = [](const char* id, std::vector<GearPartInstance> parts)
    {
        GearInstance g;
        g.gear = id;
        g.parts = std::move(parts);
        return g;
    };
    m_game.inv.set(kEquipBase + 0, gear("sword", {{"blade", "blade", "steel"}, {"hilt", "hilt", "oak"}, {"guard", "guard", "steel"}}));
    m_game.inv.set(kEquipBase + 1, gear("shield", {{"face", "shield_face", "oak"}, {"rim", "rim", "iron"}}));
    m_game.inv.set(kEquipBase + 2, gear("helm", {{"shell", "helm_shell", "iron"}}));
    m_game.inv.set(kEquipBase + 3, gear("chestplate", {{"plate", "chest_plate", "copper"}}));
    m_game.inv.set(kEquipBase + 4, gear("greaves", {{"guards", "leg_guards", "leather"}}));
    m_game.inv.set(kEquipBase + 5, gear("boots", {{"soles", "boot_soles", "leather"}}));
    m_game.inv.set(kEquipBase + 6, gear("ring", {{"band", "band", "copper"}, {"gem", "gem_setting", "ruby"}}));
    m_game.inv.set(kEquipBase + 8, gear("amulet", {{"chain", "chain", "iron"}, {"pendant", "pendant", "sapphire"}}));
    m_game.inv.addGear(gear("bow", {{"limbs", "bow_limbs", "oak"}, {"string", "bowstring", "linen"}}));
    // Stage 9: worn boots and a broken ring show their durability.
    if (auto* boots = m_game.inv.gearAt(kEquipBase + 5)) boots->durability = 40;
    if (auto* ring = m_game.inv.gearAt(kEquipBase + 6)) ring->durability = 0;
    m_game.inv.addGear(gear("staff", {{"shaft", "staff_shaft", "oak"}, {"focus", "focus_gem", "amethyst"}}));
    m_game.inv.addGear(gear("axe", {{"head", "axe_head", "iron"}, {"haft", "haft", "oak"}}));
    m_game.inv.addGear(gear("pickaxe", {{"head", "pick_head", "steel"}, {"haft", "haft", "oak"}}));
    {
        // Auto Attack, a few skills, Interact; the crafting menu open with the starter kit's stations.
        std::vector<const AbilityDef*> skills;
        for (const char* id : {"charge", "riposte", "taunt"})
            if (const AbilityDef* a = m_content.combat.ability(id)) skills.push_back(a);
        m_game.bar = defaultActionBar(m_game.inv, m_content.items, skills);
        m_game.showBuild = true;
    }
    // A potion on the bar, part way through its cooldown (Stage 9: count and sweep).
    for (auto& b : *m_game.bar)
        if (b.kind == BarKind::Empty)
        {
            b = {BarKind::Item, "minor_healing_potion"};
            m_game.cooldowns[itemCooldownHash("potion")] = {m_frameTime + 12.0, 30.0};
            break;
        }
    m_game.chat.push_back({net::ChatChannel::System, "", "", "Welcome to BlockQuest."});
    m_game.chat.push_back({net::ChatChannel::Say, "Watcher", "", "Hello there!", "LAMP"});
    m_game.chat.push_back({net::ChatChannel::Party, "Tester", "", "Ready for the crypt?"});
    m_game.chat.push_back({net::ChatChannel::Company, "Watcher", "", "Lamps lit at the hall tonight.", "LAMP"});
    m_game.chat.push_back({net::ChatChannel::Whisper, "Watcher", "Tester", "psst"});
    net::PartyState party;
    party.partyId = 1;
    party.members = {{"Tester", 1, true, true, false, 7, ItemDatabase::hashId("fighter"), 200}, {"Watcher", 2, true, false, false, 5, ItemDatabase::hashId("mage"), 120},
        {"Absent", 0, false, false, false, 3, 0, 255}};
    m_game.party = party;
    m_playerName = "Tester";
    // Toasts, so the HUD shot (and the Editor's sample) shows both kinds.
    m_game.toasts.push_back({"Gathered 2 Coal", 1e9, false});
    m_game.toasts.push_back({"Your bag is full", 1e9, true});
    FrameView view{};
    // Load the ground around the origin (or --map-at X,Z) so the minimap has something to show.
    if (m_world)
    {
        glm::vec3 centre{0.5f, 70.0f, 0.5f};
        if (auto at = m_cli.get("map-at"); at && at->find(',') != std::string::npos)
        {
            centre.x = std::stof(at->substr(0, at->find(','))) + 0.5f;
            centre.z = std::stof(at->substr(at->find(',') + 1)) + 0.5f;
            centre.y = m_world->generator().surfaceHeight(floorToInt(centre.x), floorToInt(centre.z)) + 0.5f;
        }
        m_player.position = m_playerPrev.position = centre;
        CharacterState at;
        at.position = centre;
        m_predictor.reset(at); // (online: the minimap follows the predicted position)
        m_world->setViewRadius(5);
        const auto until = Clock::now() + std::chrono::seconds(20);
        while (!m_world->settled() && Clock::now() < until)
        {
            m_world->update(centre, {0.0f, 0.0f, -1.0f});
            (void)m_world->takeMeshes(100000);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        for (int i = 0; i < 20; ++i) updateMinimap(1.0 + i);
    }
    const std::vector<std::pair<std::string, std::vector<std::string>>> shots = {
        {"login", {"login"}},
        {"crash_notice", {"login", "crash_notice"}}, // Stage 17 milestone 9
        {"update_notice", {"login", "update_notice"}}, // Stage 17 milestone 11
        {"server_select", {"server_select"}},
        {"character_select", {"character_select"}},
        {"character_create", {"character_create"}}, // Stage 16 milestone 4
        {"character_claim", {"character_select"}},  // Stage 16 milestone 7: its claim box open
        {"hud", {}},
        {"hint", {"hint"}}, // Stage 17 milestone 6
        {"announce", {}}, // Stage 16 milestone 8: a server announcement, and a moderator in chat
        {"inventory", {"inventory"}},
        {"crafting", {"crafting"}},
        {"character", {"character"}},
        {"skills", {"character"}},
        {"reputation", {"character"}},
        {"guilds", {"character"}}, // Stage 12 milestone 11: the World Guilds tab
        {"crafting_parts", {"crafting"}},
        {"crafting_addins", {"crafting"}},
        {"actions", {"actions"}},
        {"social", {"trade", "vendor"}},
        {"vendor_sell", {"vendor"}}, // Stage 13: the Sell tab, with where things fetch more
        {"bank", {"bank", "inventory"}},
        {"quest", {"quest"}},
        {"priest", {"quest"}},
        {"quest_reward", {"quest"}},
        {"bounty_board", {"quest"}},
        {"dialogue", {"dialogue"}},
        {"quests", {"quests"}},
        {"worldmap", {"worldmap"}},
        {"travel", {"travel"}},
        {"artificer", {"artificer"}},
        {"social_who", {"social"}},     // Stage 12: the Social window's Who tab
        {"social_friends", {"social"}}, // and its Friends tab
        {"mail_inbox", {"mail"}},       // Stage 12: the mail window, a letter open
        {"mail_send", {"mail"}},        // and writing one with gold and two items
        {"company_charter", {"company_charter"}}, // Stage 12: a registrar's charter form, filled in
        {"company_invite", {"company_invite"}},   // and an invite into a company
        {"company", {"company"}},                 // milestone 8: the company window, offline members shown
        {"company_hall", {"company_hall"}},       // milestone 9: a Hall Clerk's ledger, a hall to let
        {"vault", {"vault", "inventory"}},        // milestone 10: the company vault, a Member's view with its limits and log
        {"broker", {"broker"}},                   // Stage 13 milestone 6: the Broker window, a search for weapons
        {"broker_mine", {"broker"}},              // its My Listings tab
        {"broker_sell", {"broker"}},              // and its Sell tab, an item picked with its recent prices
        {"bazaar", {"bazaar"}},                   // milestone 7: a Bazaar Steward, your stall rented and stocked
        {"bazaar_stall", {"bazaar"}},             // and someone else's stall
        {"consign", {"consign"}},                 // milestone 9: the Consigner's goods for sale
        {"consign_mine", {"consign"}},            // and your own left there
        {"settings_sound", {"settings"}},         // Stage 17 milestone 2: the settings window, a tab each
        {"settings_display", {"settings"}},
        {"settings_controls", {"settings"}},
        {"settings_keys", {"settings"}},          // milestone 4: one action waits for a key
        {"settings_interface", {"settings"}},     // with the chat in its large letters behind it
        {"settings_accessibility", {"settings"}}, // with the orange and blue team colours
        {"gamemenu", {"gamemenu"}},               // milestone 3: the game menu, during a fight
        {"help", {"help"}},                       // and its Help
    };
    const i32 w = m_cli.getIntOr("width", 1600), h = m_cli.getIntOr("height", 900); // --width / --height: other screen sizes
    m_ui.setViewport({static_cast<float>(w), static_cast<float>(h)}, 1.0f);
    std::set<std::string> dumped, dumpedShown;
    for (const auto& [name, screens] : shots)
    {
        m_showSettings = name.starts_with("settings_");
        if (m_showSettings) m_uiCache.settingsTab = name.substr(9);
        m_keyCapture.reset();
        if (name == "settings_keys") m_keyCapture = KeyCapture{KeyAction::Jump, 1, 0};
        m_showMenu = name == "gamemenu";
        m_showHelp = name == "help";
        const u8 calmState = m_game.self.state;
        if (m_showMenu) m_game.self.state |= net::kStateInCombat;
        m_startup.enabled = m_showMenu; // its Characters button
        m_settings = Settings();
        if (name == "settings_interface") setOption(Opt::ChatText, 2.0f);
        else applyOption(Opt::ChatText);
        if (name == "settings_accessibility") setOption(Opt::TeamColours, 1.0f);
        m_game.showInventory = std::find(screens.begin(), screens.end(), "inventory") != screens.end();
        m_game.showCrafting = std::find(screens.begin(), screens.end(), "crafting") != screens.end();
        m_game.showCharacter = std::find(screens.begin(), screens.end(), "character") != screens.end();
        m_game.showActions = std::find(screens.begin(), screens.end(), "actions") != screens.end();
        m_uiCache.charTab = name == "skills" ? "skills" : name == "talents" ? "talents" :
            name == "reputation"                                            ? "reputation" :
            name == "guilds"                                                ? "guilds" :
                                                                              "character"; // Stage 10, 11
        m_uiCache.craftTab = name == "crafting_parts" ? "parts" : "refine";
        if (name == "crafting_addins") m_game.addIns["brew_healing"] = {"ruby"}; // one of two chosen
        else m_game.addIns.clear();
        if (name == "crafting_parts")
        {
            m_game.partId = "blade";
            m_game.materialId = "gravesteel";
        }
        if (name == "vendor_sell")
        {
            m_game.trade.reset();
            net::VendorStock vs;
            vs.vendor = 9;
            vs.name = "Outpost Trader";
            vs.buys = {"material", "refined", "part", "gear", "prop", "misc"};
            vs.sellRate = 0.3f;
            m_game.vendor = vs;
            m_game.vendorTab = 1;
        }
        else if (name == "social")
        {
            m_game.vendorTab = 0;
            net::TradeState ts;
            ts.phase = net::TradePhase::Open;
            ts.partner = "Watcher";
            ts.mine.gold = 50;
            ts.theirs.gold = 10;
            ts.theirs.items = {ItemStack{"iron_ingot", "", 4}};
            m_game.trade = ts;
            net::VendorStock vs;
            vs.vendor = 9;
            vs.name = "Outpost Trader";
            vs.items = {{ItemStack{"coal", "", 8}, 23, -1}, {ItemStack{"forge", "", 1}, 86, 3},
                {ItemStack{"recipe_gravesteel", "", 1}, 114, 2, "Requires Friendly with Townsfolk"}}; // Stage 11: a tier lock
            vs.discount = 5;
            vs.buys = {"material", "refined"};
            vs.sellRate = 0.3f;
            vs.repairRate = 0.25f;
            m_game.vendor = vs;
        }
        else
        {
            m_game.trade.reset();
            m_game.vendor.reset();
        }
        m_game.bank.reset();
        m_game.vault.reset();
        if (name == "vault")
        { // milestone 10: a Member's view: two tabs, some stock, a day's limits partly used, the log
            net::CompanyVault v;
            v.open = true;
            v.tabs = 2;
            v.slots = {{kVaultBase + 0, ItemStack{"iron_ingot", "", 40}}, {kVaultBase + 1, ItemStack{"coal", "", 64}},
                {kVaultBase + 2, ItemStack{"minor_healing_potion", "", 20}}, {kVaultBase + 3, ItemStack{"leather", "", 16}},
                {kVaultBase + 9, ItemStack{"amethyst_shard", "", 5}}, {kVaultBase + 10, ItemStack{"rune_swift", "", 2}}};
            v.gold = 1240;
            v.goldLeft = 50;
            v.itemsLeft = 3;
            v.log = {{120, "Tester took 150 gold from the purse."}, {300, "Tester took 4 Minor Healing Potion from the vault."},
                {2400, "Ilsa put 16 Leather in the vault."}, {7200, "Aldric paid 600 gold into the purse."},
                {90000, "100 gold rent paid from the purse."}, {600000, "Aldric leased Company hall, Ashford for 500 gold."}};
            m_game.vault = v;
            m_game.vaultTab = 0;
        }
        if (name == "bank")
        { // three tabs of four, a few things on the first, the next tab for 2500
            net::BankState b;
            b.banker = 9;
            b.tabs = 3;
            b.maxTabs = 4;
            b.nextTabPrice = 2500;
            b.slots = {{kBankBase + 0, ItemStack{"iron_ingot", "", 24}}, {kBankBase + 1, ItemStack{"coal", "", 60}},
                {kBankBase + 2, ItemStack{"minor_healing_potion", "", 12}}, {kBankBase + 9, ItemStack{"amethyst_shard", "", 7}},
                {kBankBase + 10, ItemStack{"rune_swift", "", 1}}, {kBankBase + 40, ItemStack{"leather", "", 8}}};
            m_game.bank = b;
            m_game.bankTab = 0;
        }
        // Quests: two under way (the tracker shows them on every shot), a guard with one to hand
        // in and one to offer, and the log.
        m_game.quests = QuestLog{};
        if (name == "quests") // Stage 11: rumors heard: two open leads, one closed (its quest is done) and one without
            for (const char* r : {"crypt_lights", "temple_needs_hands", "guild_pays_for_runes", "desert_caravan"})
                if (m_content.rumors.find(r)) m_game.quests.hear(r);
        for (const auto& [id, progress] : std::vector<std::pair<std::string, std::vector<u32>>>{{"the_bandits_orders", {1}}, {"rest_for_the_restless", {3}}})
            if (m_content.quests.find(id)) m_game.quests.active.push_back({id, progress});
        m_game.questsAt = m_frameTime;
        if ((name == "quests" || name == "quest_reward") && m_content.quests.find("the_last_watch"))
        { // Stage 11: the third chapter of a chain, timed, with a reward to choose
            m_game.quests.done = {"into_the_crypt", "wolves_at_the_gate"};
            m_game.quests.active.insert(m_game.quests.active.begin(), {"the_last_watch", {name == "quests" ? 2u : 5u}, {}, 543});
        }
        if (name == "worldmap" && m_content.quests.find("into_the_crypt")) m_game.quests.active.push_back({"into_the_crypt", {0, 0}}); // crypts marked
        m_game.questOffer.reset();
        if (name == "quest" && m_content.quests.find("wolves_at_the_gate"))
        {
            net::QuestOffer o;
            o.source = static_cast<u8>(QuestSourceKind::Npc);
            o.entity = 9;
            o.name = "Town Guard";
            o.entries = {{"wolves_at_the_gate", net::QuestOfferState::Offer}, {"the_bandits_orders", net::QuestOfferState::TurnIn}};
            m_game.questOffer = o;
            m_game.questPick = "wolves_at_the_gate";
        }
        if (name == "quest_reward" && m_content.quests.find("the_last_watch"))
        { // Stage 11: handing in a quest with a reward to choose; the second is picked
            net::QuestOffer o;
            o.source = static_cast<u8>(QuestSourceKind::Npc);
            o.entity = 9;
            o.name = "Town Guard";
            o.entries = {{"the_last_watch", net::QuestOfferState::TurnIn}};
            m_game.questOffer = o;
            m_game.questPick = "the_last_watch";
            m_game.questReward = 1;
        }
        if (name == "bounty_board" && m_content.quests.find("bounty_road_bandits"))
        { // Stage 11: a bounty board's contracts this rotation, one picked
            net::QuestOffer o;
            o.source = static_cast<u8>(QuestSourceKind::Block);
            o.name = "Bounty Board";
            o.entries = {{"bounty_cull_the_wolves", net::QuestOfferState::Offer}, {"bounty_road_bandits", net::QuestOfferState::Offer},
                {"bounty_skeletons", net::QuestOfferState::Offer}, {"bounty_bone_mages", net::QuestOfferState::Offer}};
            m_game.questOffer = o;
            m_game.questPick = "bounty_road_bandits";
        }
        if (name == "priest")
        { // Stage 11: a priest who binds and heals, with 23 seconds still to wait
            net::QuestOffer o;
            o.source = static_cast<u8>(QuestSourceKind::Npc);
            o.entity = 10;
            o.name = "Temple Priest";
            o.bind = true;
            o.boundTo = "Ashford";
            o.heals = true;
            o.healReadyIn = 23;
            m_game.questOffer = o;
            m_game.questOfferAt = static_cast<double>(SDL_GetTicks()) / 1000.0;
            m_game.questPick.clear();
        }
        m_game.dialogue.reset();
        if (name == "dialogue")
        { // Stage 11: an innkeeper with three answers
            net::DialogueState d;
            d.entity = 11;
            d.speaker = "Innkeeper";
            d.text = "Evening, Aldric! Come in out of the cold. There's stew on, and the beds are dry, which is more than most inns between here and the mountains can say.";
            d.choices = {{0, "What's the news around here?"}, {1, "I'd like a room for the night."}, {3, "Just passing through. Goodbye."}};
            m_game.dialogue = d;
        }
        m_game.showQuests = name == "quests";
        m_hintShot = name == "hint" ? "hit_it" : "";
        m_worldMap.shown = name == "worldmap";
        m_game.commission.reset();
        if (name == "artificer")
        { // a level-1 character with two vouchers: a weapon, Might and Swift picked
            m_game.commission = ClientApp::GameplayState::Commission{12, "Artificer", 0, {0, 3}};
            m_game.inv.add(ItemStack{m_content.config.artificer.voucher, {}, 2}, m_content.items);
        }
        m_game.announceUntil = 0.0;
        if (name == "announce") // Stage 16 milestone 8
        {
            m_game.announcement = "The server restarts at 21:00 UTC for an update. Find an inn, sell what you must, and be back in ten minutes.";
            m_game.announceUntil = 1e18;
            m_game.chat.push_back({net::ChatChannel::System, "", "", "[Announcement] " + m_game.announcement});
            m_game.chat.push_back({net::ChatChannel::World, "Moe", "", "Ask me if anything looks wrong.", "LAMP", true});
        }
        m_game.showSocial = name.starts_with("social_");
        m_game.socialTab = name == "social_friends" ? "friends" : "who";
        if (m_game.showSocial)
        { // Stage 12: five online, two friends online and one off, one ignored
            net::WhoList who;
            who.total = 5;
            who.rows = {{"Aldric", 22, "knight", "Heatherworth", ""}, {"Brannoc", 7, "fighter", "Forest", ""}, {"Ilsa", 15, "mage", "Sunken Crypt", ""},
                {"Maren", 3, "healer", "Plains", ""}, {"Tobin", 19, "fighter_discipline", "Stonereach Hold", ""}};
            m_game.who = who;
            m_game.friends.friends = {{"Ilsa", true, 15}, {"Corwen", false, 0}, {"Brannoc", true, 7}};
            m_game.friends.ignores = {"Grimsby"};
        }
        m_game.company = {};
        if (name == "vault") // its title shows the tag
        {
            m_game.company.id = 3;
            m_game.company.name = "The Iron Lanterns";
            m_game.company.tag = "LAMP";
        }
        m_game.charterHidden = 0;
        m_game.hallHidden = 0;
        m_game.companyInvite.reset();
        if (name == "company_charter")
        { // Stage 12: the form filled in
            m_game.company.registrar = 9;
            m_game.company.charterCost = 100;
            if (ui::Node* r = m_ui.screen("company_charter"))
            {
                if (ui::Node* n = r->find("charter.name")) n->edit.setText("The Iron Lanterns");
                if (ui::Node* n = r->find("charter.tag")) n->edit.setText("lamp");
            }
        }
        m_game.showCompany = name == "company";
        m_game.companyEdit.clear();
        if (name == "company")
        { // Stage 12: an Officer's view of a five-member company, offline members ticked on
            using M = net::CompanyState::Member;
            m_game.company.id = 3;
            m_game.company.name = "The Iron Lanterns";
            m_game.company.tag = "LAMP";
            m_game.company.rank = net::CompanyRank::Officer;
            m_game.company.motd = "Barrow raid Friday at dusk. Bring torches and anything that cuts wights.";
            m_game.company.members = {M{"Aldric", net::CompanyRank::Leader, true, 12, 41, "Founder. Keeps the lamps lit"}, M{"Tester", net::CompanyRank::Officer, true, 7, 30, "Quartermaster"},
                M{"Ilsa", net::CompanyRank::Member, true, 15, 12, "Healer, ask before pulling"}, M{"Corwen", net::CompanyRank::Member, false, 0, 20, "Away until spring"},
                M{"Brannoc", net::CompanyRank::Initiate, false, 0, 0, ""}};
            m_game.company.gold = 1240; // milestone 9: the purse and a leased hall
            m_game.company.hall = "Company hall, Ashford";
            m_game.company.rentDays = 4;
            m_game.company.rentDue = 100;
            if (ui::Node* r = m_ui.screen("company"))
                if (ui::Node* off = r->find("co.offline")) off->checked = true;
        }
        if (name == "company_hall")
        { // milestone 9: the leader of a company with the down payment in its purse, at a hall to let
            m_game.company.id = 3;
            m_game.company.name = "The Iron Lanterns";
            m_game.company.tag = "LAMP";
            m_game.company.rank = net::CompanyRank::Leader;
            m_game.company.gold = 640;
            m_game.company.clerk = 11;
            m_game.company.hallName = "Company hall, Ashford";
            m_game.company.hallDown = 500;
            m_game.company.hallRent = 100;
            m_game.company.rentPeriod = 7;
        }
        if (name == "company_invite")
        {
            m_game.companyInvite = net::CompanyInvite{"Aldric", "Order of the Ember", "EMB"};
            m_game.companyInviteAt = m_frameTime;
        }
        m_game.showMail = name.starts_with("mail_"); // no mailboxAt: nothing to walk away from
        m_game.mailboxAt.reset();
        m_game.mailSending = name == "mail_send";
        m_game.mail = {};
        m_game.mailSlots.clear();
        m_game.mailCounts.clear();
        if (m_game.showMail)
        { // Stage 12: four letters (one unread with gold and items, one returned), the first open
            using L = net::MailState::Letter;
            m_game.mail.letters = {
                L{4, "Ilsa", "Wolf pelts for the cloak", "Here are the pelts I promised, and a little for the tailor. Mind the stitching on the hood; she charges extra for that.", 250,
                    {ItemStack{"leather", "", 8}, ItemStack{"minor_healing_potion", "", 3}}, 0, 29u * 86400 + 5000},
                L{3, "Brannoc", "Crypt run on Sunday?", "We need a healer. Bring torches.", 0, {}, net::MailState::kRead, 26u * 86400},
                L{2, "Corwen", "Your iron", "You never came for it, so back it comes.", 0, {ItemStack{"iron_ingot", "", 20}}, net::MailState::kReturned | net::MailState::kRead, 12u * 86400},
                L{1, "Maren", "Thanks!", "The potions saved us in the marsh.", 0, {}, net::MailState::kRead, 3u * 86400}};
            m_game.mailOpen = 4;
            if (m_game.mailSending)
            {
                if (ui::Node* r = m_ui.screen("mail"))
                {
                    const std::pair<const char*, const char*> fields[] = {{"mail.to", "Aldric"}, {"mail.subject", "Ore for the forge"},
                        {"mail.body", "As promised: coal and ingots. Pay me back in arrows."}, {"mail.gold", "120"}};
                    for (const auto& [id, text] : fields)
                        if (ui::Node* n = r->find(id)) n->edit.setText(text);
                }
                m_game.inv.add(ItemStack{"coal", "", 30}, m_content.items);
                m_game.inv.add(ItemStack{"iron_ingot", "", 12}, m_content.items);
                for (int i = 0; i < kInventorySlots; ++i)
                    if (const auto* st = std::get_if<ItemStack>(&m_game.inv.at(i)); st && (st->item == "coal" || st->item == "iron_ingot"))
                    {
                        m_game.mailSlots.push_back(i);
                        m_game.mailCounts.push_back(st->item == "coal" ? 20u : 0u);
                    }
            }
        }
        m_game.market.reset();
        if (name.starts_with("broker"))
        { // Stage 13 milestone 6: a Broker with a page of swords, your two listings, or hide being sold
            net::MarketState ms;
            ms.broker = 9;
            ms.yours = 2;
            ms.maxListings = 20;
            ms.feePerDay = 0.01f;
            ms.cut = 0.05f;
            ms.feeMin = 1;
            ms.days = {1, 3, 7};
            ms.defaultDays = 3;
            GearInstance sword;
            sword.gear = "sword";
            sword.parts = {{"blade", "blade", "iron"}, {"hilt", "hilt", "oak"}, {"guard", "guard", "iron"}};
            GearInstance swift = sword;
            swift.affixes = {"swift"};
            m_game.broker = {};
            m_game.broker.searched = true;
            if (name == "broker")
            {
                ms.view = 1;
                ms.total = 3;
                ms.rows = {{12, sword, 64, "Ilsa", 2 * 86400 + 5 * 3600, false}, {15, swift, 140, "Brannoc", 6 * 86400, false},
                    {9, ItemStack{"blade", "iron", 1}, 30, "Corwen", 3 * 3600, true}};
                m_game.broker.kind = 1; // Weapons
            }
            else
            {
                ms.view = 0;
                ms.total = 2;
                ms.rows = {{9, ItemStack{"blade", "iron", 1}, 30, "You", 3 * 3600, true}, {21, ItemStack{"hide", "", 12}, 36, "You", 6 * 86400, true}};
                m_game.broker.tab = name == "broker_mine" ? 1 : 2;
            }
            if (name == "broker_sell")
            {
                m_game.inv.add(ItemStack{"hide", "", 16}, m_content.items);
                for (int i = 0; i < kInventorySlots; ++i)
                    if (const auto* st = std::get_if<ItemStack>(&m_game.inv.at(i)); st && st->item == "hide") m_game.broker.sellSlot = i;
                ms.historyName = "Hide";
                ms.history = {{30, 10, 3600}, {12, 4, 7200}, {40, 10, 86400}, {6, 2, 2 * 86400}};
                if (ui::Node* r = m_ui.screen("broker"))
                {
                    if (ui::Node* n = r->find("broker.sell.count")) n->edit.setText("16");
                    if (ui::Node* n = r->find("broker.sell.price")) n->edit.setText("50");
                }
            }
            m_game.market = ms;
        }
        m_game.bazaar.reset();
        if (name.starts_with("bazaar"))
        { // milestone 7: Ashford's Bazaar, four stalls (yours with three things on it), or Ilsa's stall
            net::BazaarState bs;
            bs.npc = 9;
            bs.town = "Ashford";
            bs.rentPerDay = 40;
            bs.maxDays = 7;
            bs.slots = 12;
            bs.cut = 0.02f;
            GearInstance sword;
            sword.gear = "sword";
            sword.parts = {{"blade", "blade", "iron"}, {"hilt", "hilt", "oak"}, {"guard", "guard", "iron"}};
            bs.goods = {{4, sword, 70}, {5, ItemStack{"hide", "", 8}, 24}, {6, ItemStack{"minor_healing_potion", "", 3}, 18}};
            if (name == "bazaar")
            {
                bs.stalls = {{1, "Ilsa", 3 * 86400, 5, false}, {2, "Stallholder", 4 * 86400 + 7200, 3, true}, {3, "", 0, 0, false}, {4, "", 0, 0, false}};
                bs.focus = 2;
                bs.yourStall = "Stall 2, Ashford";
                bs.yourSecondsLeft = 4 * 86400 + 7200;
            }
            else
            {
                bs.kind = 1;
                bs.stalls = {{1, "Ilsa", 3 * 86400, 3, false}};
                bs.focus = 1;
            }
            m_game.bazaarUi = {};
            m_game.bazaarUi.days = 2;
            m_game.bazaar = bs;
        }
        m_game.consign.reset();
        if (name.starts_with("consign"))
        { // milestone 9: Ashford's Consigner, four things for sale (two yours)
            net::ConsignState cg;
            cg.npc = 9;
            cg.town = "Ashford";
            cg.cut = 0.15f;
            cg.days = 7;
            cg.maxItems = 10;
            GearInstance helm;
            helm.gear = "helm";
            helm.parts = {{"shell", "helm_shell", "iron"}, {"lining", "lining", "leather"}};
            const net::MarketRow coal{11, ItemStack{"coal", "", 20}, 45, "Stallholder", 6 * 86400 + 3600, true, ""};
            const net::MarketRow hide{12, ItemStack{"hide", "", 6}, 30, "Ilsa", 2 * 86400, false, ""};
            const net::MarketRow helmRow{13, helm, 140, "Stallholder", 5 * 86400, true, ""};
            const net::MarketRow potion{14, ItemStack{"minor_healing_potion", "", 2}, 16, "Brannoc", 3 * 3600, false, ""};
            cg.rows = {coal, hide, potion, helmRow};
            cg.total = 4;
            cg.mine = {coal, helmRow};
            m_game.consignUi = {};
            m_game.consignUi.tab = name == "consign" ? 0 : 1;
            m_game.consign = cg;
        }
        m_game.caravan.reset();
        if (name == "travel")
        { // a Caravan Master's list: three towns, nearest first
            net::CaravanState c;
            c.master = 9;
            c.from = "Heatherworth";
            c.destinations = {{{1, 0}, "Ashford", 9, 380}, {{-1, 2}, "Millbrook Cross", 21, 1640}, {{4, -3}, "Stonereach Hold", 250, 26400}};
            m_game.caravan = c;
        }
        if (name == "worldmap" && m_world)
        { // explored ground around the origin and the nearest town (visited), a bind point and two pins
            net::MapState ms;
            ms.full = true;
            Exploration ex;
            for (float x = -700.0f; x <= 700.0f; x += 48.0f)
                for (float z = -450.0f; z <= 450.0f; z += 48.0f)
                    if ((x * x) / (700.0f * 700.0f) + (z * z) / (450.0f * 450.0f) <= 1.0f) ex.reveal(x, z);
            const auto towns = townsAround(m_world->generator(), 0, 0, 2048);
            const TownPlan* near = nullptr;
            for (const auto& t : towns)
                if (t && (!near || std::hypot(t->site.centerX, t->site.centerZ) < std::hypot(near->site.centerX, near->site.centerZ))) near = t.get();
            if (near)
            {
                ex.reveal(static_cast<float>(near->site.centerX), static_cast<float>(near->site.centerZ), 300.0f);
                for (float f = 0.0f; f <= 1.0f; f += 0.05f) ex.reveal(near->site.centerX * f, near->site.centerZ * f); // the way there
                ms.towns = {{near->site.regionX, near->site.regionZ}};
                ms.hasBind = true;
                ms.bindX = static_cast<f32>(near->site.centerX) + 50.0f; // (clear of the town's marker)
                ms.bindZ = static_cast<f32>(near->site.centerZ) - 40.0f;
                ms.bindName = near->site.name;
            }
            for (const MapCell& c : ex.cells()) ms.cells.push_back(c);
            m_game.worldMap = {};
            m_game.worldMap.apply(ms);
            m_worldMap.pins = {{180.0f, -140.0f}, {-320.0f, 210.0f}};
            m_worldMap.zoom = 2;
            m_worldMap.follow = true;
            m_worldMap.queueDirty = true;
            for (int i = 0; i < 2000 && (m_worldMap.queueDirty || !m_worldMap.queue.empty()); ++i) updateWorldMap(1.0);
        }
        if (name == "login" || name == "crash_notice" || name == "update_notice" || name == "server_select" || name == "character_select" || name == "character_create" || name == "character_claim")
        {
            m_startup.username = "Adventurer";
            m_startup.accountId = "Adventurer";
            m_startup.directHost = "127.0.0.1:27015";
            m_startup.servers = {
                {"local", "Local Server", "127.0.0.1", 27015, "Local", "Online", "Low", 12},
                {"eu", "Ironhaven", "eu.blockquest.example", 27015, "EU", "Maintenance", "—", -1},
                {"na", "Timberwatch", "na.blockquest.example", 27015, "NA", "Online", "Medium", 48, "", "0.18.0", true}, // Stage 17 milestone 11
            };
            m_startup.selectedServer = 0;
            m_startup.serverStatus = "Sample server list (realm directory not yet connected).";
            m_startup.serverError = false;
            m_startup.characters = {
                {"1", "Kaelen", 12, "Fighter", "Timberwatch"},
                {"2", "Lyra", 7, "Mage", "Oakhaven"},
            };
            m_startup.selectedCharacter = 0;
            m_startup.charStatus.clear();
            m_startup.charError = false;
            m_startup.creating = name == "character_create";
            m_startup.claiming = m_startup.lobby = name == "character_claim";
            if (m_startup.claiming)
            {
                m_startup.maxSlots = 4;
                m_startup.claimKeys = {"127.0.0.1_27015.key", "192.168.1.20_27015.key"};
                m_startup.claimKey = 1;
            }
            m_crashReport = name == "crash_notice" ? "C:/Users/Mira/AppData/Local/BlockQuest/crashes/crash_20261227_210512_4711" : "";
            m_startup.newRelease.reset();
            if (name == "update_notice")
                m_startup.newRelease = net::ClientRelease{"0.18.0", "https://example.com/blockquest/releases/v0.18.0",
                    "Boats, and harbours to leave from.\n\nThe wolves near the starting towns are fewer, and the first quests say where to go next."};
            if (name == "login") // Stage 16 milestone 5: a Master Server with three providers
            {
                m_startup.masterUrl = "https://master.example";
                m_startup.providers = {"google", "github", "discord"};
            }
            m_startup.createName = "Mira";
            m_startup.createClass = m_content.combat.starters().empty() ? std::string() : m_content.combat.starters().front()->id;
            if (!m_content.appearance.empty()) m_startup.createLook = m_content.appearance.randomLook("humanoid", 7);
            m_flow = name == "login" || name == "crash_notice" || name == "update_notice" ? AppFlow::Login : (name == "server_select" ? AppFlow::ServerSelect : AppFlow::CharacterSelect);
            bindStartupUi();
            for (const std::string& s : m_ui.screenNames()) m_ui.show(s, false);
            for (int pass = 0; pass < 2; ++pass)
            {
                updateStartupUi();
                m_ui.layout();
                m_ui.draw(m_uiDraw, 1.0);
            }
            const auto img = ui::rasterize(m_uiDraw, m_ui.atlas(), w, h, 0x3A5068FF);
            const auto out = std::filesystem::path(dir) / (name + ".png");
            if (!ui::writePng(img, out)) return 1;
            BQ_LOG_INFO("ui", "wrote {}", out.generic_string());
            continue;
        }
        m_flow = AppFlow::InGame;
        m_ui.show("login", false);
        m_ui.show("server_select", false);
        m_ui.show("character_select", false);
        m_game.questSel = name == "quests" ? (m_content.quests.find("the_last_watch") ? "the_last_watch" : "rest_for_the_restless") : "";
        for (int pass = 0; pass < 2; ++pass) // the second pass sees the first one's layout
        {
            updateHud(view, 1.0);
            updateInventoryUi();
            updateBankUi();
            updateVaultUi();
            updateCraftingUi();
            updateCharacterUi();
            updateDungeonUi(view, 1.0);
            updateSocialUi(view, 1.0);
            updateQuestUi();
            updateHintUi(0.0);
            updateMinimap(30.0 + pass);
            updateWorldMap(30.0 + pass);
            updateTravelUi();
            updateArtificerUi();
            updateSocialWindow();
            updateMailWindow();
            updateBrokerUi();
            updateBazaarUi();
            updateConsignUi();
            updateCompanyUi();
            updateTownUi(30.0 + pass);
            updateSettingsUi();
            updateMenuUi();
            m_ui.show("hud", true);
            m_ui.show("chat", true);
            m_ui.show("party", true);
            m_ui.layout();
            // The add-ins shot scrolls the recipe list to the healing potion's card (after the
            // first pass has laid it out).
            if (name == "crafting_addins" && pass == 0)
                if (ui::Node* r = m_ui.screen("crafting"); r && r->find("craft.body") && !r->find("craft.body")->children.empty())
                {
                    ui::Node& list = *r->find("craft.body")->children.front();
                    const RecipeDef* heal = m_content.items.recipe("brew_healing");
                    for (const auto& card : list.children)
                        if (heal && !card->children.empty() && !card->children.front()->children.empty() && card->children.front()->children.front()->text == heal->name)
                            list.scrollY = card->rect.y - list.rect.y - 4.0f;
                }
            m_ui.draw(m_uiDraw, 1.0);
        }
        m_game.self.state = calmState;
        // --ui-dump DIR: each screen's bound tree as JSON, the Editor's sample data. A screen is
        // written from the first shot that shows it (or the first shot, if none does).
        if (auto dump = m_cli.get("ui-dump"))
        {
            std::filesystem::create_directories(*dump);
            for (const auto& s : m_ui.screenNames())
            {
                const auto file = std::filesystem::path(*dump) / (s + ".json");
                const bool shown = m_ui.visible(s);
                if (!shown && dumped.contains(s)) continue;
                if (shown && dumpedShown.contains(s)) continue;
                std::ofstream(file, std::ios::binary) << m_ui.dumpScreen(s);
                dumped.insert(s);
                if (shown) dumpedShown.insert(s);
            }
        }
        const auto img = ui::rasterize(m_uiDraw, m_ui.atlas(), w, h, 0x3A5068FF);
        const auto out = std::filesystem::path(dir) / (name + ".png");
        if (!ui::writePng(img, out)) return 1;
        BQ_LOG_INFO("ui", "wrote {}", out.generic_string());
    }
    return 0;
}

} // namespace bq::client
