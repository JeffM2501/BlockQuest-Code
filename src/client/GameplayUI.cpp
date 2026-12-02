// ClientApp, Stage 3 gameplay: the client's mirror of its inventory and stats, player actions,
// and the Dear ImGui prototype UI (inventory + paper doll, crafting, HUD). The server is
// authoritative: every change is a PlayerAction, and the UI only shows what the server sent.
// See docs/ITEMS_AND_CRAFTING.md.
#include "ClientApp.h"

#include "bq/core/Log.h"
#include "bq/items/Crafting.h"
#include "bq/script/ScriptHost.h"
#include "bq/sim/PlayerSim.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <glm/vec4.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <set>

namespace bq::client
{

namespace
{

constexpr double kToastSeconds = 4.0;
const char* const kBarKeys[kActionBarSlots] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "-", "="};

int barSlotForKey(int key)
{
    if (key >= SDLK_1 && key <= SDLK_9) return key - SDLK_1;
    if (key == SDLK_0) return 9;
    if (key == SDLK_MINUS) return 10;
    if (key == SDLK_EQUALS) return 11;
    return -1;
}
constexpr i32 kStationReach = 4;       // matches the server
constexpr i32 kStationLabelRange = 16; // debug labels (F1 overlay) for stations this close
const char* const kStations[] = {"workbench", "forge", "runeforge"};
// Debug labels: the crafting stations first (kStations order), then other placeable props.
const char* const kLabelled[] = {"workbench", "forge", "runeforge", "campfire", "lantern"};
constexpr int kCraftStations = static_cast<int>(std::size(kStations));

ImU32 toImColor(u32 rgba, float shade = 1.0f, u8 alpha = 255)
{
    auto c = [&](int shift)
    { return static_cast<u8>(std::clamp(static_cast<float>((rgba >> shift) & 0xFF) * shade, 0.0f, 255.0f)); };
    return IM_COL32(c(24), c(16), c(8), alpha);
}

std::string statLabel(const std::string& key)
{
    std::string s = key;
    std::replace(s.begin(), s.end(), '_', ' ');
    if (!s.empty()) s[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));
    return s;
}

std::string formatStat(double v)
{
    char buf[32];
    if (std::abs(v - std::round(v)) < 1e-4) std::snprintf(buf, sizeof buf, "%.0f", v);
    else std::snprintf(buf, sizeof buf, "%.2f", v);
    return buf;
}

void statLines(std::vector<std::string>& out, const StatMap& s, const char* prefix = "  ")
{
    for (const auto& [k, v] : s)
        if (std::abs(v) > 1e-6) out.push_back(prefix + statLabel(k) + ": " + (v > 0 ? "+" : "") + formatStat(v));
}

} // namespace

// ---- setup / messages ---------------------------------------------------------------------------

void ClientApp::initGameplayClient()
{
    m_baseParams = m_params;
    // UI-only Lua: tooltip hooks of gear / affix modules and scripts/client. Gameplay effects
    // (events, gather hooks) only ever run on the server.
    m_uiScripts = std::make_unique<script::ScriptHost>(m_assets.vfs);
    std::set<std::string> paths;
    for (const auto& g : m_content.items.gearTemplates())
        if (!g.script.empty()) paths.insert(g.script);
    for (const auto& a : m_content.items.affixes())
        if (!a.script.empty()) paths.insert(a.script);
    for (const auto& f : m_assets.vfs.list("assets:/scripts/client"))
        if (f.ends_with(".lua")) paths.insert(f);
    size_t ok = 0;
    for (const auto& p : paths) ok += m_uiScripts->loadScript(p) ? 1 : 0;
#if !defined(BQ_SHIPPING)
    m_uiScripts->enableHotReload("assets:/scripts");
#endif
    BQ_LOG_INFO("client", "UI scripts: {} of {} loaded", ok, paths.size());
#if !defined(BQ_SHIPPING)
    if (m_cli.has("open-ui")) m_game.showInventory = m_game.showCrafting = true; // visual QA
#endif
}

bool ClientApp::handleGameplayMessage(net::MessageType type, const net::Packet& p)
{
    switch (type)
    {
        case net::MessageType::InventoryState:
        case net::MessageType::InventoryDelta:
            if (auto u = net::decodeInventoryUpdate(p))
            {
                if (u->full) m_game.inv = Inventory{};
                for (auto& s : u->slots) m_game.inv.set(s.ref, std::move(s.content));
                m_game.inv.takeDirty();
                m_game.haveInventory = true;
            }
            return true;
        case net::MessageType::PlayerStats:
            if (auto s = net::decodePlayerStats(p))
            {
                m_game.stats.clear();
                for (const auto& [k, v] : s->stats) m_game.stats[k] = v;
                const auto stat = [&](const char* k, double d)
                { auto it = m_game.stats.find(k); return it == m_game.stats.end() ? d : it->second; };
                // Prediction must move exactly like the server: same stat-scaled params.
                m_params = sim::scaledParams(m_baseParams, static_cast<float>(stat("move_speed", 1.0)), static_cast<float>(stat("jump_power", 1.0)));
            }
            return true;
        case net::MessageType::ActionResult:
            if (auto r = net::decodeActionResult(p))
            {
                if (!r->ok) toast(r->message.empty() ? "Can't do that" : r->message, true);
                else if (!r->message.empty()) toast(r->message);
            }
            return true;
        case net::MessageType::ServerMessage:
            if (auto m = net::decodeServerMessage(p)) toast(m->text);
            return true;
        case net::MessageType::BlockUpdate:
            if (auto b = net::decodeBlockUpdate(p)) m_world->applyBlockUpdate(b->x, b->y, b->z, Voxel{b->voxel});
            return true;
        case net::MessageType::EntityAppearance:
            if (auto a = net::decodeEntityAppearance(p)) m_game.appearances[a->id] = std::move(*a);
            return true;
        case net::MessageType::ActionBarState:
            if (auto b = net::decodeActionBarState(p)) m_game.bar = b->bar;
            return true;
        case net::MessageType::GatherProgress:
            if (auto g = net::decodeGatherProgress(p))
            {
                if (g->state == net::GatherState::Active)
                {
                    m_game.gather = *g;
                    m_game.gatherStart = ImGui::GetTime();
                }
                else
                {
                    m_game.gather.reset();
                    if (!g->message.empty()) toast(g->message, g->state == net::GatherState::Cancelled);
                }
            }
            return true;
        default: return handleCombatMessage(type, p);
    }
}

u32 ClientApp::sendAction(net::ActionKind kind, std::vector<i32> ints, std::vector<std::string> strs)
{
    if (!m_online)
    {
        toast("Connect to a server to use items", true);
        return 0;
    }
    net::PlayerAction a;
    a.requestId = m_game.nextRequest++;
    a.kind = kind;
    a.ints = std::move(ints);
    a.strs = std::move(strs);
    m_net.send(net::Channel::Control, net::encode(a), true);
    return a.requestId;
}

void ClientApp::toast(std::string text, bool error)
{
    m_game.toasts.push_back({std::move(text), ImGui::GetTime() + kToastSeconds, error});
    while (m_game.toasts.size() > 6) m_game.toasts.pop_front();
}

void ClientApp::onGameplayKey(int key)
{
    if (const int slot = barSlotForKey(key); slot >= 0)
    {
        useBarSlot(slot, key);
        return;
    }
    if (key == SDLK_E)
    {
        if (!interactWithNpc()) interact(true);
        return;
    }
    if (key == SDLK_X)
    {
        pickupTarget();
        return;
    }
    if (key == SDLK_I)
    {
        m_game.showInventory = !m_game.showInventory;
        if (m_game.showInventory) setMouseLook(false);
    }
    else if (key == SDLK_C)
    {
        m_game.showCrafting = !m_game.showCrafting;
        if (m_game.showCrafting) setMouseLook(false);
    }
    else if (key == SDLK_K)
    {
        m_game.showActions = !m_game.showActions;
        if (m_game.showActions) setMouseLook(false);
    }
}

void ClientApp::onGameplayKeyUp(int key)
{
    if (m_game.holdingUse && (key == SDLK_E || (m_game.heldBarKey != 0 && key == m_game.heldBarKey)))
    {
        m_game.holdingUse = false;
        m_game.heldBarKey = 0;
        if (m_game.gather) sendAction(net::ActionKind::GatherStop);
        m_game.gather.reset();
    }
}

// E / the Interact action. Held (a key): releasing it stops gathering, as does looking away.
// Clicked on the bar: the gather runs to the end unless you move away (the server cancels).
void ClientApp::interact(bool hold)
{
    const auto& t = m_game.target ? m_game.target : m_game.lastTarget;
    if (!t) return;
    const BlockDef& def = m_content.blockRegistry.def(t->voxel.material());
    if (def.loot) sendAction(net::ActionKind::UseBlock, {t->cell.x, t->cell.y, t->cell.z});
    else if (def.gather)
    {
        sendAction(net::ActionKind::GatherStart, {t->cell.x, t->cell.y, t->cell.z});
        m_game.holdingUse = hold;
    }
}

void ClientApp::pickupTarget()
{
    const auto& t = m_game.target ? m_game.target : m_game.lastTarget;
    if (t) sendAction(net::ActionKind::PickupProp, {t->cell.x, t->cell.y, t->cell.z});
}

void ClientApp::onGameplayMouse(int button)
{
    // A left click in the world places the placeable armed from the action bar against the
    // targeted face. Shift keeps it armed for another one.
    if (button != SDL_BUTTON_LEFT || !m_game.haveInventory) return;
    if (m_game.armedItem.empty())
    {
        if (m_game.softTarget) m_game.currentTarget = m_game.softTarget; // clicking a mob selects it
        if (const AbilityDef* basic = m_content.combat.ability(basicAttackFor(m_game.inv, m_content.items))) castAbility(*basic);
        return;
    }
    if (!m_game.target)
    {
        toast("Point at the ground to place it", true);
        return;
    }
    int slot = -1;
    for (int i = 0; i < kInventorySlots && slot < 0; ++i)
        if (const auto* st = std::get_if<ItemStack>(&m_game.inv.at(i)); st && st->item == m_game.armedItem) slot = i;
    if (slot < 0)
    {
        m_game.armedItem.clear();
        return;
    }
    const glm::ivec3 at = m_game.target->cell + m_game.target->normal;
    sendAction(net::ActionKind::PlaceProp, {slot, at.x, at.y, at.z});
    if (!ImGui::GetIO().KeyShift) m_game.armedItem.clear();
}

void ClientApp::setBarSlot(int slot, BarKind kind, const std::string& id)
{
    sendAction(net::ActionKind::SetBarSlot, {slot}, {nameOf(kind), kind == BarKind::Empty ? std::string() : id});
}

void ClientApp::useBarSlot(int slot, int key)
{
    if (!m_game.bar || slot < 0 || slot >= kActionBarSlots) return;
    const BarSlot& s = (*m_game.bar)[static_cast<size_t>(slot)];
    if (s.kind == BarKind::Item)
    {
        const StackItemDef* d = m_content.items.item(s.id);
        if (!d) return;
        if (m_game.armedItem == s.id) m_game.armedItem.clear(); // pressing it again cancels
        else if (m_game.inv.count(s.id) == 0) toast("No " + d->name + " left", true);
        else m_game.armedItem = s.id;
        return;
    }
    if (s.kind == BarKind::Ability)
    {
        if (const AbilityDef* a = m_content.combat.ability(s.id)) castAbility(*a);
        return;
    }
    if (s.kind != BarKind::Action) return;
    if (s.id == "interact")
    {
        interact(key != 0);
        if (key != 0 && m_game.holdingUse) m_game.heldBarKey = key;
    }
    else if (s.id == "pickup") pickupTarget();
    else if (s.id == "inventory") onGameplayKey(SDLK_I);
    else if (s.id == "crafting") onGameplayKey(SDLK_C);
    else if (s.id == "fly") toggleFly();
    else if (s.id == "camera") toggleCamera();
}

void ClientApp::updateInteraction(double)
{
    m_game.target.reset();
    if (!m_online)
    {
        m_game.lastTarget.reset();
        return;
    }
    // In third person the cursor aims; over a window it aims at nothing (the last world target is
    // kept, so clicking Interact on the bar still has something to act on).
    if (m_thirdPerson && !m_mouseLook && ImGui::GetIO().WantCaptureMouse && !m_game.holdingUse) return;
    m_game.target = targetRay(5.5f);
    m_game.lastTarget = m_game.target;
    // Looking away from the node while holding E cancels the gather.
    if (m_game.holdingUse && m_game.gather &&
        (!m_game.target || m_game.target->cell != glm::ivec3(m_game.gather->x, m_game.gather->y, m_game.gather->z)))
    {
        sendAction(net::ActionKind::GatherStop);
        m_game.gather.reset();
        m_game.holdingUse = false;
    }
}

bool ClientApp::stationNearby(const std::string& block) const
{
    if (block.empty()) return true;
    return std::find(m_game.nearbyStations.begin(), m_game.nearbyStations.end(), block) != m_game.nearbyStations.end();
}

// ---- item descriptions ----------------------------------------------------------------------------

std::vector<std::string> ClientApp::describeSlot(const SlotContent& c)
{
    const ItemDatabase& db = m_content.items;
    std::vector<std::string> out;
    if (const auto* s = std::get_if<ItemStack>(&c))
    {
        out.push_back(db.displayName(s->item, s->variant) + (s->count > 1 ? "  x" + std::to_string(s->count) : ""));
        if (const PartDef* part = db.part(s->item))
        {
            const MaterialDef* m = db.material(s->variant);
            out.push_back("Part" + (m ? " - " + m->name + " (tier " + std::to_string(m->tier) + ")" : std::string()));
            StatMap st;
            for (const auto& [k, v] : part->stats) st[k] += v * (m ? m->multiplier : 1.0);
            if (m)
                for (const auto& [k, v] : m->bonus) st[k] += v;
            statLines(out, st);
        }
        else if (const StackItemDef* d = db.item(s->item))
        {
            static const char* kCats[] = {"Material", "Refined material", "Rune", "Placeable", "Item"};
            out.push_back(kCats[static_cast<int>(d->category)]);
            if (const MaterialDef* m = db.materialForItem(d->id)) out.push_back("  Crafting material: " + m->name + " (tier " + std::to_string(m->tier) + ")");
            if (const AffixDef* a = db.affix(d->affix))
            {
                out.push_back("  Applies \"" + a->name + "\" at a runeforge");
                statLines(out, a->flat, "    ");
                for (const auto& [k, v] : a->percent) out.push_back("    " + statLabel(k) + ": +" + formatStat(v * 100.0) + "%");
                if (m_uiScripts && !a->script.empty())
                    for (auto& line : m_uiScripts->callHookStrings(a->script, "tooltip", {})) out.push_back("    " + line);
            }
            if (d->category == ItemCategory::Prop) out.push_back("  Put it on the action bar to place it");
        }
    }
    else if (const auto* g = std::get_if<GearInstance>(&c))
    {
        const GearDef* gd = db.gear(g->gear);
        std::string name = gd ? gd->name : g->gear;
        if (!g->parts.empty())
            if (const MaterialDef* m = db.material(g->parts.front().material)) name = m->name + " " + name;
        for (const auto& a : g->affixes)
            if (const AffixDef* ad = db.affix(a)) name = ad->name + " " + name;
        if (g->upgrade > 0) name += " +" + std::to_string(g->upgrade);
        out.push_back(name);
        if (gd) out.push_back(std::string(equipSlotName(equipIndexFor(gd->slot))) + (gd->tool.empty() ? "" : " - gathering tool (" + gd->tool + ")"));
        for (const auto& p : g->parts) out.push_back("  " + statLabel(p.slot) + ": " + db.displayName(p.part, p.material));
        out.push_back("Stats:");
        statLines(out, gearStats(*g, db));
        for (const auto& a : g->affixes)
        {
            const AffixDef* ad = db.affix(a);
            if (!ad) continue;
            out.push_back("Affix: " + ad->name);
            for (const auto& [k, v] : ad->percent) out.push_back("  " + statLabel(k) + ": +" + formatStat(v * 100.0) + "%");
            if (m_uiScripts && !ad->script.empty())
                for (auto& line : m_uiScripts->callHookStrings(ad->script, "tooltip", {})) out.push_back("  " + line);
        }
        if (m_uiScripts && gd && !gd->script.empty())
            for (auto& line : m_uiScripts->callHookStrings(gd->script, "tooltip", {{"upgrade", static_cast<double>(g->upgrade)}})) out.push_back(line);
    }
    return out;
}

// ---- slots ----------------------------------------------------------------------------------------

void ClientApp::drawItemSlot(int ref, float size)
{
    const ItemDatabase& db = m_content.items;
    const SlotContent& c = m_game.inv.at(ref);
    ImGui::PushID(ref);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("slot", {size, size});
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p1{p0.x + size, p0.y + size};
    dl->AddRectFilled(p0, p1, Inventory::isEquip(ref) ? IM_COL32(40, 36, 52, 220) : IM_COL32(30, 30, 34, 220), 4.0f);
    dl->AddRect(p0, p1, hovered ? IM_COL32(255, 220, 120, 255) : IM_COL32(90, 90, 100, 255), 4.0f);

    u32 color = 0;
    std::string label;
    u32 count = 0;
    if (const auto* s = std::get_if<ItemStack>(&c))
    {
        if (const MaterialDef* m = db.material(s->variant)) color = m->color;
        else if (const StackItemDef* d = db.item(s->item)) color = d->color;
        label = db.displayName(s->item, s->variant);
        count = s->count;
    }
    else if (const auto* g = std::get_if<GearInstance>(&c))
    {
        if (!g->parts.empty())
            if (const MaterialDef* m = db.material(g->parts.front().material)) color = m->color;
        const GearDef* gd = db.gear(g->gear);
        label = gd ? gd->name : g->gear;
        if (!g->affixes.empty()) dl->AddRect({p0.x + 2, p0.y + 2}, {p1.x - 2, p1.y - 2}, IM_COL32(150, 200, 255, 200), 4.0f, 0, 2.0f);
        if (g->upgrade > 0)
        {
            const std::string up = "+" + std::to_string(g->upgrade);
            dl->AddText({p1.x - ImGui::CalcTextSize(up.c_str()).x - 3, p0.y + 2}, IM_COL32(255, 230, 120, 255), up.c_str());
        }
    }
    else if (Inventory::isEquip(ref))
    {
        const char* n = equipSlotName(ref - kEquipBase);
        dl->AddText({p0.x + 4, p0.y + size * 0.5f - 7}, IM_COL32(120, 120, 140, 255), n);
    }
    // Colour swatch with two letters of the name.
    auto swatch = [&](ImDrawList* d, ImVec2 a, ImVec2 b)
    {
        const float in = size * 0.18f;
        d->AddRectFilled({a.x + in, a.y + in}, {b.x - in, b.y - in}, toImColor(color), 3.0f);
        std::string abbr;
        for (size_t i = 0; i < label.size() && abbr.size() < 2; ++i)
            if (i == 0 || label[i - 1] == ' ') abbr += label[i];
        d->AddText({a.x + in + 3, a.y + in + 2}, IM_COL32(0, 0, 0, 200), abbr.c_str());
    };
    if (color) swatch(dl, p0, p1);
    if (count > 1)
    {
        const std::string n = std::to_string(count);
        dl->AddText({p1.x - ImGui::CalcTextSize(n.c_str()).x - 3, p1.y - 16}, IM_COL32(255, 255, 255, 255), n.c_str());
    }

    // Drag and drop: bag <-> bag moves (shift = half), gear onto equipment equips.
    if (!std::holds_alternative<std::monostate>(c) && ImGui::BeginDragDropSource())
    {
        ImGui::SetDragDropPayload("BQ_SLOT", &ref, sizeof(int));
        // Preview of the dragged item next to the cursor.
        const ImVec2 q0 = ImGui::GetCursorScreenPos();
        ImGui::Dummy({size, size});
        if (color) swatch(ImGui::GetWindowDrawList(), q0, {q0.x + size, q0.y + size});
        ImGui::SameLine();
        ImGui::TextUnformatted(count > 1 ? (label + " x" + std::to_string(count)).c_str() : label.c_str());
        ImGui::EndDragDropSource();
    }
    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("BQ_SLOT"))
        {
            const int from = *static_cast<const int*>(pl->Data);
            if (Inventory::isBag(from) && Inventory::isBag(ref))
            {
                u32 n = 0;
                if (ImGui::GetIO().KeyShift)
                    if (const auto* s = std::get_if<ItemStack>(&m_game.inv.at(from))) n = std::max<u32>(1, s->count / 2);
                sendAction(net::ActionKind::Move, {from, ref, static_cast<i32>(n)});
            }
            else if (Inventory::isBag(from) && Inventory::isEquip(ref))
            {
                sendAction(net::ActionKind::Equip, {from});
            }
            else if (Inventory::isEquip(from) && Inventory::isBag(ref))
            {
                sendAction(net::ActionKind::Unequip, {from});
            }
        }
        ImGui::EndDragDropTarget();
    }
    // Right click: context menu (action bar shortcut, equip / unequip, split).
    const bool filled = !std::holds_alternative<std::monostate>(c);
    if (hovered && filled && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup("slot_menu");
    if (ImGui::BeginPopup("slot_menu"))
    {
        ImGui::TextColored({1.0f, 0.86f, 0.5f, 1.0f}, "%s", label.c_str());
        ImGui::Separator();
        auto firstEmpty = [&](int from, int to)
        {
            for (int i = from; i < to; ++i)
                if (std::holds_alternative<std::monostate>(m_game.inv.at(i))) return i;
            return -1;
        };
        if (Inventory::isEquip(ref))
        {
            if (ImGui::MenuItem("Unequip")) sendAction(net::ActionKind::Unequip, {ref});
        }
        else
        {
            const auto* st = std::get_if<ItemStack>(&c);
            const StackItemDef* sd = st ? db.item(st->item) : nullptr;
            if (sd && sd->category == ItemCategory::Prop && m_game.bar)
            {
                const ActionBar& bar = *m_game.bar;
                const BarSlot entry{BarKind::Item, sd->id};
                const bool onBar = std::find(bar.begin(), bar.end(), entry) != bar.end();
                int free = -1;
                for (int i = 0; i < kActionBarSlots && free < 0; ++i)
                    if (bar[static_cast<size_t>(i)].kind == BarKind::Empty) free = i;
                if (ImGui::MenuItem(onBar ? "On the action bar" : "Add to action bar", nullptr, false, !onBar && free >= 0))
                    setBarSlot(free, BarKind::Item, sd->id);
                if (ImGui::MenuItem("Place", nullptr, false, true)) m_game.armedItem = sd->id;
            }
            if (std::holds_alternative<GearInstance>(c) && ImGui::MenuItem("Equip")) sendAction(net::ActionKind::Equip, {ref});
            if (count > 1)
            {
                const int free = firstEmpty(0, kInventorySlots);
                if (ImGui::MenuItem("Split stack", nullptr, false, free >= 0))
                    sendAction(net::ActionKind::Move, {ref, free, static_cast<i32>(count / 2)});
            }
        }
        ImGui::EndPopup();
    }
    if (hovered && filled && !ImGui::IsPopupOpen("slot_menu"))
    {
        ImGui::BeginTooltip();
        const auto lines = describeSlot(c);
        for (size_t i = 0; i < lines.size(); ++i)
        {
            if (i == 0) ImGui::TextColored({1.0f, 0.86f, 0.5f, 1.0f}, "%s", lines[i].c_str());
            else ImGui::TextUnformatted(lines[i].c_str());
        }
        ImGui::TextDisabled("Right click: menu   Drag to move, shift-drag to split");
        ImGui::EndTooltip();
    }
    ImGui::PopID();
}

// ---- windows --------------------------------------------------------------------------------------

void ClientApp::drawInventoryWindow()
{
    if (!m_game.showInventory) return;
    ImGui::SetNextWindowPos({ImGui::GetIO().DisplaySize.x - 800.0f, 60.0f}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({780, 500}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Inventory (I)", &m_game.showInventory))
    {
        ImGui::End();
        return;
    }
    if (!m_online || !m_game.haveInventory)
    {
        ImGui::TextDisabled(m_online ? "Waiting for the server..." : "Inventory needs a server connection.");
        ImGui::End();
        return;
    }
    const float slot = 44.0f;
    ImGui::BeginChild("doll", {3 * slot + 2 * ImGui::GetStyle().ItemSpacing.x + 90.0f, 0.0f});
    ImGui::SeparatorText("Equipment");
    // Paper doll: 3 columns x 3 rows.
    const int layout[3][3] = {{8, 2, 6}, {0, 3, 1}, {7, 4, 5}}; // amulet helm ring1 / weapon chest offhand / ring2 legs boots
    for (const auto& row : layout)
    {
        for (int i = 0; i < 3; ++i)
        {
            if (i) ImGui::SameLine();
            drawItemSlot(kEquipBase + row[i], slot);
        }
    }
    ImGui::SeparatorText("Stats");
    const StatMap& base = m_content.config.playerStats;
    if (ImGui::BeginTable("stats", 3, ImGuiTableFlags_SizingFixedFit))
    {
        ImGui::TableSetupColumn("Stat");
        ImGui::TableSetupColumn("Base");
        ImGui::TableSetupColumn("Final");
        ImGui::TableHeadersRow();
        for (const auto& [k, v] : m_game.stats)
        {
            const double b = base.contains(k) ? base.at(k) : 0.0;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(statLabel(k).c_str());
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", formatStat(b).c_str());
            ImGui::TableNextColumn();
            const ImVec4 col = v > b + 1e-6 ? ImVec4{0.5f, 1.0f, 0.5f, 1.0f} : v < b - 1e-6 ? ImVec4{1.0f, 0.5f, 0.5f, 1.0f} :
                                                                                              ImVec4{1, 1, 1, 1};
            ImGui::TextColored(col, "%s", formatStat(v).c_str());
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();
    ImGui::SameLine(0.0f, 16.0f);
    ImGui::BeginChild("bag", {0.0f, 0.0f});
    ImGui::SeparatorText("Bag");
    for (int i = 0; i < kInventorySlots; ++i)
    {
        if (i % 9) ImGui::SameLine();
        drawItemSlot(i, slot);
    }
    ImGui::Spacing();
    ImGui::TextDisabled("Drag placeables onto the action bar. Drop onto the bin to discard.");
    ImGui::Button("Discard (drop here)", {200, 28});
    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("BQ_SLOT")) sendAction(net::ActionKind::Discard, {*static_cast<const int*>(pl->Data), 0});
        ImGui::EndDragDropTarget();
    }
    ImGui::EndChild();
    ImGui::End();
}

void ClientApp::drawCraftingWindow()
{
    if (!m_game.showCrafting) return;
    const ItemDatabase& db = m_content.items;
    ImGui::SetNextWindowPos({20.0f, 60.0f}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({560, 480}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Crafting (C)", &m_game.showCrafting))
    {
        ImGui::End();
        return;
    }
    if (!m_online || !m_game.haveInventory)
    {
        ImGui::TextDisabled("Crafting needs a server connection.");
        ImGui::End();
        return;
    }
    std::string stations;
    for (const auto& s : m_game.nearbyStations) stations += (stations.empty() ? "" : ", ") + s;
    ImGui::Text("Nearby stations: %s", stations.empty() ? "none (hand crafting only)" : stations.c_str());
    const Inventory& inv = m_game.inv;
    auto have = [&](const std::string& item, u32 n)
    { return inv.count(item) >= n; };
    auto needLine = [&](const std::string& item, u32 n)
    {
        const bool ok = have(item, n);
        ImGui::TextColored(ok ? ImVec4{0.7f, 1.0f, 0.7f, 1.0f} : ImVec4{1.0f, 0.45f, 0.45f, 1.0f}, "  %u x %s (have %u)", n,
            db.displayName(item).c_str(), inv.count(item));
        return ok;
    };
    auto gearChoices = [&]()
    {
        std::vector<int> refs;
        for (int i = 0; i < kEquipSlots; ++i)
            if (inv.gearAt(kEquipBase + i)) refs.push_back(kEquipBase + i);
        for (int i = 0; i < kInventorySlots; ++i)
            if (inv.gearAt(i)) refs.push_back(i);
        return refs;
    };
    auto gearName = [&](int ref)
    {
        const auto lines = describeSlot(inv.at(ref));
        return (lines.empty() ? std::string("?") : lines[0]) + (Inventory::isEquip(ref) ? " (equipped)" : "");
    };

    if (ImGui::BeginTabBar("craft"))
    {
        if (ImGui::BeginTabItem("Refine"))
        {
            for (const auto& r : db.recipes())
            {
                ImGui::PushID(r.id.c_str());
                const bool station = stationNearby(r.station);
                ImGui::SeparatorText((r.name + (r.station.empty() ? "" : "  [" + r.station + "]")).c_str());
                bool ok = station;
                for (const auto& in : r.inputs) ok &= needLine(in.item, in.count);
                std::string outs;
                for (const auto& o : r.outputs) outs += (outs.empty() ? "" : ", ") + std::to_string(o.count) + " x " + db.displayName(o.item);
                ImGui::Text("  -> %s", outs.c_str());
                ImGui::BeginDisabled(!ok);
                if (ImGui::SmallButton("Craft")) sendAction(net::ActionKind::Refine, {}, {r.id});
                ImGui::EndDisabled();
                if (!station)
                {
                    ImGui::SameLine();
                    ImGui::TextDisabled("needs a %s nearby", r.station.c_str());
                }
                ImGui::PopID();
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Parts"))
        {
            if (m_game.partId.empty() && !db.parts().empty()) m_game.partId = db.parts().front().id;
            const PartDef* part = db.part(m_game.partId);
            if (ImGui::BeginCombo("Part", part ? part->name.c_str() : "-"))
            {
                for (const auto& p : db.parts())
                    if (ImGui::Selectable(p.name.c_str(), p.id == m_game.partId)) m_game.partId = p.id;
                ImGui::EndCombo();
            }
            part = db.part(m_game.partId);
            if (part)
            {
                const MaterialDef* mat = db.material(m_game.materialId);
                if (mat && !part->accepts(mat->category)) mat = nullptr;
                if (ImGui::BeginCombo("Material", mat ? mat->name.c_str() : "-"))
                {
                    for (const auto& m : db.materials())
                        if (part->accepts(m.category) && ImGui::Selectable((m.name + "  (tier " + std::to_string(m.tier) + ")").c_str(), mat && m.id == mat->id))
                            m_game.materialId = m.id;
                    ImGui::EndCombo();
                }
                mat = db.material(m_game.materialId);
                if (mat && part->accepts(mat->category))
                {
                    const auto lines = describeSlot(ItemStack{part->id, mat->id, 1});
                    for (size_t i = 1; i < lines.size(); ++i) ImGui::TextUnformatted(lines[i].c_str());
                    ImGui::Text("Costs:");
                    const bool ok = needLine(mat->item, static_cast<u32>(part->cost)) && stationNearby("workbench");
                    ImGui::BeginDisabled(!ok);
                    if (ImGui::Button("Craft part")) sendAction(net::ActionKind::CraftPart, {}, {part->id, mat->id});
                    ImGui::EndDisabled();
                    if (!stationNearby("workbench"))
                    {
                        ImGui::SameLine();
                        ImGui::TextDisabled("needs a workbench nearby");
                    }
                }
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Assemble"))
        {
            if (m_game.gearId.empty() && !db.gearTemplates().empty()) m_game.gearId = db.gearTemplates().front().id;
            const GearDef* gd = db.gear(m_game.gearId);
            if (ImGui::BeginCombo("Gear", gd ? gd->name.c_str() : "-"))
            {
                for (const auto& g : db.gearTemplates())
                    if (ImGui::Selectable((g.name + "  (" + equipSlotName(equipIndexFor(g.slot)) + ")").c_str(), g.id == m_game.gearId))
                    {
                        m_game.gearId = g.id;
                        m_game.assembleSlots.clear();
                    }
                ImGui::EndCombo();
            }
            gd = db.gear(m_game.gearId);
            if (gd)
            {
                m_game.assembleSlots.resize(gd->parts.size(), -1);
                GearInstance preview;
                preview.gear = gd->id;
                bool ok = stationNearby("workbench");
                for (size_t i = 0; i < gd->parts.size(); ++i)
                {
                    const auto& ps = gd->parts[i];
                    int& sel = m_game.assembleSlots[i];
                    const auto* cur = Inventory::isBag(sel) ? std::get_if<ItemStack>(&inv.at(sel)) : nullptr;
                    if (cur && std::find(ps.accepts.begin(), ps.accepts.end(), cur->item) == ps.accepts.end())
                    {
                        sel = -1;
                        cur = nullptr;
                    }
                    const std::string shown = cur ? db.displayName(cur->item, cur->variant) : (ps.optional ? "(none - optional)" : "(choose)");
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::BeginCombo(statLabel(ps.name).c_str(), shown.c_str()))
                    {
                        if (ps.optional && ImGui::Selectable("(none)", sel < 0)) sel = -1;
                        for (int b = 0; b < kInventorySlots; ++b)
                            if (const auto* st = std::get_if<ItemStack>(&inv.at(b));
                                st && std::find(ps.accepts.begin(), ps.accepts.end(), st->item) != ps.accepts.end())
                                if (ImGui::Selectable((db.displayName(st->item, st->variant) + "  (slot " + std::to_string(b + 1) + ")").c_str(), sel == b)) sel = b;
                        ImGui::EndCombo();
                    }
                    ImGui::PopID();
                    if (cur) preview.parts.push_back({ps.name, cur->item, cur->variant});
                    else if (!ps.optional) ok = false;
                }
                ImGui::SeparatorText("Preview");
                std::vector<std::string> lines;
                statLines(lines, gearStats(preview, db));
                for (const auto& l : lines) ImGui::TextUnformatted(l.c_str());
                ImGui::BeginDisabled(!ok);
                if (ImGui::Button("Assemble")) sendAction(net::ActionKind::Assemble, m_game.assembleSlots, {gd->id});
                ImGui::EndDisabled();
                if (!stationNearby("workbench"))
                {
                    ImGui::SameLine();
                    ImGui::TextDisabled("needs a workbench nearby");
                }
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Upgrade"))
        {
            const auto refs = gearChoices();
            if (refs.empty()) ImGui::TextDisabled("No gear to upgrade.");
            for (int ref : refs)
                if (ImGui::Selectable(gearName(ref).c_str(), m_game.selectedGear == ref)) m_game.selectedGear = ref;
            if (const GearInstance* g = inv.gearAt(m_game.selectedGear))
            {
                ImGui::Separator();
                const MaterialDef* m = g->parts.empty() ? nullptr : db.material(g->parts.front().material);
                if (g->upgrade >= kMaxUpgrade) ImGui::TextDisabled("Fully upgraded (+%d).", kMaxUpgrade);
                else if (m && !m->item.empty())
                {
                    ImGui::Text("+%d -> +%d (stats x%.2f -> x%.2f) costs:", g->upgrade, g->upgrade + 1, 1.0 + 0.08 * g->upgrade, 1.0 + 0.08 * (g->upgrade + 1));
                    const bool ok = needLine(m->item, upgradeCost(*g)) && stationNearby("forge");
                    ImGui::BeginDisabled(!ok);
                    if (ImGui::Button("Upgrade")) sendAction(net::ActionKind::Upgrade, {m_game.selectedGear});
                    ImGui::EndDisabled();
                    if (!stationNearby("forge"))
                    {
                        ImGui::SameLine();
                        ImGui::TextDisabled("needs a forge nearby");
                    }
                }
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Affix"))
        {
            const auto refs = gearChoices();
            ImGui::TextDisabled("Gear (max %d affixes):", kMaxAffixes);
            for (int ref : refs)
                if (ImGui::Selectable(gearName(ref).c_str(), m_game.selectedGear == ref)) m_game.selectedGear = ref;
            ImGui::TextDisabled("Rune:");
            bool anyRune = false;
            for (int b = 0; b < kInventorySlots; ++b)
            {
                const auto* st = std::get_if<ItemStack>(&inv.at(b));
                const StackItemDef* d = st ? db.item(st->item) : nullptr;
                if (!d || d->category != ItemCategory::Rune) continue;
                anyRune = true;
                if (ImGui::Selectable((d->name + "  x" + std::to_string(st->count) + "##" + std::to_string(b)).c_str(), m_game.selectedRune == b)) m_game.selectedRune = b;
            }
            if (!anyRune) ImGui::TextDisabled("  No runes (craft them at a runeforge, or find them in chests).");
            const bool ok = inv.gearAt(m_game.selectedGear) && Inventory::isBag(m_game.selectedRune) && stationNearby("runeforge");
            ImGui::BeginDisabled(!ok);
            if (ImGui::Button("Apply rune")) sendAction(net::ActionKind::Affix, {m_game.selectedGear, m_game.selectedRune});
            ImGui::EndDisabled();
            if (!stationNearby("runeforge"))
            {
                ImGui::SameLine();
                ImGui::TextDisabled("needs a runeforge nearby");
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

void ClientApp::drawGameplayHud(const FrameView& view)
{
    const double now = ImGui::GetTime();
    updateInteraction(now);
    // Stations (client-side scan of streamed voxels; the server re-checks): the ones within reach
    // enable recipes, and every one within kStationLabelRange gets a debug label.
    if (m_online && now >= m_game.nextStationScan)
    {
        m_game.nextStationScan = now + 0.5;
        m_game.nearbyStations.clear();
        m_game.stationCells.clear();
        constexpr int kKinds = static_cast<int>(std::size(kLabelled));
        std::array<std::optional<MaterialId>, kKinds> ids{};
        for (int k = 0; k < kKinds; ++k)
            if (auto id = m_content.blockRegistry.find(kLabelled[k])) ids[static_cast<size_t>(k)] = *id;
        std::array<bool, kKinds> near{};
        const glm::vec3 c = m_player.position + glm::vec3(0.0f, 1.0f, 0.0f);
        const i32 cx = floorToInt(c.x), cy = floorToInt(c.y), cz = floorToInt(c.z);
        constexpr i32 r = kStationLabelRange;
        for (i32 y = cy - r; y <= cy + r; ++y)
            for (i32 z = cz - r; z <= cz + r; ++z)
                for (i32 x = cx - r; x <= cx + r; ++x)
                {
                    const auto m = m_world->voxelAt(x, y, z).material();
                    for (int k = 0; k < kKinds; ++k)
                    {
                        if (!ids[static_cast<size_t>(k)] || m != *ids[static_cast<size_t>(k)]) continue;
                        const bool inReach = k < kCraftStations && std::abs(x - cx) <= kStationReach && std::abs(y - cy) <= kStationReach &&
                            std::abs(z - cz) <= kStationReach;
                        near[static_cast<size_t>(k)] = near[static_cast<size_t>(k)] || inReach;
                        m_game.stationCells.push_back({{x, y, z}, k, inReach});
                    }
                }
        for (int k = 0; k < kCraftStations; ++k)
            if (near[static_cast<size_t>(k)]) m_game.nearbyStations.push_back(kStations[k]);
    }
    if (!m_online) m_game.stationCells.clear();
    if (m_uiScripts) m_uiScripts->pollHotReload();

    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    // Debug labels over stations (with the F1 overlay): green when close enough to craft with.
    if (m_showOverlay)
    {
        ImDrawList* bg = ImGui::GetBackgroundDrawList();
        for (const auto& s : m_game.stationCells)
        {
            const glm::vec3 p = glm::vec3(s.cell) + glm::vec3(0.5f, 1.35f, 0.5f);
            const glm::vec4 clip = view.viewProj * glm::vec4(p, 1.0f);
            if (clip.w <= 0.1f) continue;
            const float sx = (clip.x / clip.w * 0.5f + 0.5f) * ds.x, sy = (1.0f - (clip.y / clip.w * 0.5f + 0.5f)) * ds.y;
            if (sx < 0.0f || sy < 0.0f || sx > ds.x || sy > ds.y) continue;
            const BlockDef& def = m_content.blockRegistry.def(m_world->voxelAt(s.cell.x, s.cell.y, s.cell.z).material());
            std::string text = def.name + "  " + std::to_string(static_cast<int>(glm::length(p - view.cameraPos) + 0.5f)) + " m";
            if (!text.empty()) text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
            const ImVec2 ts = ImGui::CalcTextSize(text.c_str());
            const ImVec2 a{sx - ts.x * 0.5f - 4.0f, sy - ts.y - 2.0f};
            bg->AddRectFilled(a, {a.x + ts.x + 8.0f, a.y + ts.y + 4.0f}, IM_COL32(0, 0, 0, 150), 3.0f);
            bg->AddText({a.x + 4.0f, a.y + 2.0f}, s.inReach ? IM_COL32(140, 255, 150, 255) : s.kind < kCraftStations ? IM_COL32(255, 225, 140, 255) :
                                                                                                                       IM_COL32(225, 230, 240, 255),
                text.c_str());
        }
    }
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    // Toasts, bottom-left upward.
    while (!m_game.toasts.empty() && m_game.toasts.front().until < now) m_game.toasts.pop_front();
    float y = ds.y - 120.0f;
    for (auto it = m_game.toasts.rbegin(); it != m_game.toasts.rend(); ++it)
    {
        const float a = static_cast<float>(std::clamp(it->until - now, 0.0, 1.0));
        const ImVec2 ts = ImGui::CalcTextSize(it->text.c_str());
        dl->AddRectFilled({16, y - 4}, {28 + ts.x, y + ts.y + 4}, IM_COL32(0, 0, 0, static_cast<int>(150 * a)), 4.0f);
        dl->AddText({22, y}, it->error ? IM_COL32(255, 120, 110, static_cast<int>(255 * a)) : IM_COL32(230, 240, 255, static_cast<int>(255 * a)), it->text.c_str());
        y -= ts.y + 12.0f;
    }
    // Target outline (and the ghost cell when a prop is selected) + interaction hint.
    if (m_game.target)
    {
        auto outline = [&](glm::ivec3 c, ImU32 col)
        {
            ImVec2 pts[8];
            for (int i = 0; i < 8; ++i)
            {
                const glm::vec3 p = glm::vec3(c) + glm::vec3(i & 1 ? 1.0f : 0.0f, i & 2 ? 1.0f : 0.0f, i & 4 ? 1.0f : 0.0f);
                const glm::vec4 clip = view.viewProj * glm::vec4(p, 1.0f);
                if (clip.w <= 0.05f) return;
                pts[i] = {(clip.x / clip.w * 0.5f + 0.5f) * ds.x, (1.0f - (clip.y / clip.w * 0.5f + 0.5f)) * ds.y};
            }
            const int e[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
            for (const auto& ed : e) dl->AddLine(pts[ed[0]], pts[ed[1]], col, 1.5f);
        };
        const BlockDef& def = m_content.blockRegistry.def(m_game.target->voxel.material());
        outline(m_game.target->cell, IM_COL32(255, 255, 255, 160));
        const StackItemDef* sel = m_game.armedItem.empty() ? nullptr : m_content.items.item(m_game.armedItem);
        const bool placing = sel && sel->category == ItemCategory::Prop;
        if (placing)
        {
            // Mirrors the server: on partial-height / ramp terrain the prop takes the partial's
            // place, standing on the full block beneath it.
            glm::ivec3 at = m_game.target->cell + m_game.target->normal;
            const BlockRegistry& blocks = m_content.blockRegistry;
            const Voxel under = m_world->voxelAt(at.x, at.y - 1, at.z), base = m_world->voxelAt(at.x, at.y - 2, at.z);
            if (!under.isEmpty() && under.shape() != VoxelShape::Full && !blocks.def(under.material()).replaceable &&
                !blocks.def(under.material()).gather && !blocks.def(under.material()).loot && !base.isEmpty() &&
                base.shape() == VoxelShape::Full && blocks.opaqueCube(base.material()))
                at.y -= 1;
            outline(at, IM_COL32(120, 255, 140, 200));
        }
        std::string hint;
        if (def.loot) hint = "E: open " + def.name;
        else if (def.gather)
            hint = "Hold E: gather " + def.name +
                (def.gather->tool.empty() ? std::string() : std::string(def.gather->toolRequired ? "  (needs " : "  (faster with ") + def.gather->tool + ")");
        if (placing) hint = "Left click: place " + sel->name + "   Right click / Esc: cancel";
        if (!hint.empty())
        {
            const ImVec2 ts = ImGui::CalcTextSize(hint.c_str());
            const glm::vec2 at = targetScreenPoint();
            dl->AddText({at.x - ts.x * 0.5f, at.y + 22.0f}, IM_COL32(255, 255, 255, 220), hint.c_str());
        }
    }
    // Armed but pointing at nothing placeable: say what's armed next to the cursor.
    if (!m_game.armedItem.empty() && !m_game.target)
    {
        if (const StackItemDef* sel = m_content.items.item(m_game.armedItem))
        {
            const std::string hint = "Placing " + sel->name + ": point at the ground   (right click / Esc: cancel)";
            const ImVec2 ts = ImGui::CalcTextSize(hint.c_str());
            const glm::vec2 at = targetScreenPoint();
            dl->AddText({at.x - ts.x * 0.5f, at.y + 22.0f}, IM_COL32(255, 230, 160, 230), hint.c_str());
        }
    }
    if (!m_game.armedItem.empty() && m_game.haveInventory && m_game.inv.count(m_game.armedItem) == 0) m_game.armedItem.clear();
    if (m_online && !m_thirdPerson)
    {
        dl->AddLine({ds.x * 0.5f - 6, ds.y * 0.5f}, {ds.x * 0.5f + 6, ds.y * 0.5f}, IM_COL32(255, 255, 255, 200), 1.5f);
        dl->AddLine({ds.x * 0.5f, ds.y * 0.5f - 6}, {ds.x * 0.5f, ds.y * 0.5f + 6}, IM_COL32(255, 255, 255, 200), 1.5f);
    }
    // Gather progress bar (animated locally from the server's duration).
    if (m_game.gather)
    {
        const float prog = m_game.gather->seconds > 0.0f ? static_cast<float>((now - m_game.gatherStart) / m_game.gather->seconds) : 0.0f;
        const float w = 240.0f, h = 14.0f, x = ds.x * 0.5f - w * 0.5f, by = ds.y * 0.5f + 40.0f;
        dl->AddRectFilled({x, by}, {x + w, by + h}, IM_COL32(0, 0, 0, 160), 3.0f);
        dl->AddRectFilled({x + 2, by + 2}, {x + 2 + (w - 4) * std::clamp(prog, 0.0f, 1.0f), by + h - 2}, IM_COL32(120, 220, 120, 230), 2.0f);
    }
    drawCombatHud(view);
    drawDungeonHud(view);
    drawSocialHud(view);
    drawActionBar();
    drawInventoryWindow();
    drawCraftingWindow();
    drawActionsWindow();
    drawCharacterWindow();
    drawClassPicker();
}

// ---- action bar (ADR-0015) ---------------------------------------------------------------------

void ClientApp::drawActionBar()
{
    if (!m_online || !m_game.bar) return;
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    const float s = 44.0f, gap = 4.0f, pad = 6.0f;
    const float w = kActionBarSlots * s + (kActionBarSlots - 1) * gap + 2 * pad;
    ImGui::SetNextWindowPos({ds.x * 0.5f - w * 0.5f, ds.y - s - 2 * pad - 8.0f});
    ImGui::SetNextWindowSize({w, s + 2 * pad});
    ImGui::SetNextWindowBgAlpha(0.35f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {pad, pad});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, gap});
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav;
    if (ImGui::Begin("##actionbar", nullptr, flags))
    {
        const ActionBar& bar = *m_game.bar;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        for (int i = 0; i < kActionBarSlots; ++i)
        {
            if (i) ImGui::SameLine();
            const BarSlot& slot = bar[static_cast<size_t>(i)];
            ImGui::PushID(i);
            const ImVec2 p0 = ImGui::GetCursorScreenPos(), p1{p0.x + s, p0.y + s};
            // Fires on release over the button, so starting a drag doesn't trigger it.
            const bool pressed = ImGui::InvisibleButton("btn", {s, s});
            const bool hovered = ImGui::IsItemHovered();
            if (pressed && !ImGui::GetDragDropPayload()) useBarSlot(i, 0);
            if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && slot.kind != BarKind::Empty) setBarSlot(i, BarKind::Empty, {});

            // What's on it.
            u32 color = 0;
            std::string name, desc;
            u32 count = 0;
            bool usable = true;
            if (slot.kind == BarKind::Action)
            {
                if (const ActionDef* a = findAction(slot.id))
                {
                    color = a->color;
                    name = a->name;
                    desc = a->description;
                }
                const auto& t = m_game.target ? m_game.target : m_game.lastTarget;
                if (slot.id == "interact")
                {
                    const BlockDef* def = t ? &m_content.blockRegistry.def(t->voxel.material()) : nullptr;
                    usable = def && (def->gather || def->loot);
                }
                else if (slot.id == "pickup") usable = t.has_value();
                else if (slot.id == "fly") usable = m_net.welcome() && m_net.welcome()->allowFly;
            }
            else if (slot.kind == BarKind::Item)
            {
                if (const StackItemDef* d = m_content.items.item(slot.id))
                {
                    color = d->color;
                    name = d->name;
                    desc = "Arm it, then left click the ground to place it (shift: keep placing).";
                }
                count = m_game.haveInventory ? m_game.inv.count(slot.id) : 0;
                usable = count > 0;
            }
            double cdLeft = 0.0, cdTotal = 0.0;
            if (slot.kind == BarKind::Ability)
                if (const AbilityDef* a = m_content.combat.ability(slot.id))
                {
                    color = a->color;
                    name = a->name;
                    desc = a->description;
                    if (a->cost > 0.0) desc += "\nCosts " + std::to_string(static_cast<int>(a->cost)) + (a->resource == ResourceKind::Mana ? " mana" : " stamina");
                    if (a->castTime > 0.0) desc += "   Cast " + std::to_string(a->castTime).substr(0, 3) + " s";
                    if (a->cooldown > 0.0) desc += "   Cooldown " + std::to_string(static_cast<int>(a->cooldown)) + " s";
                    if (!a->weapon.empty() && a->weapon != "melee") desc += "\nNeeds a " + a->weapon;
                    const u32 h = ItemDatabase::hashId(a->id);
                    const bool known = m_game.character && std::find(m_game.character->abilities.begin(), m_game.character->abilities.end(), h) != m_game.character->abilities.end();
                    const double have = a->resource == ResourceKind::Mana ? m_game.self.mana : a->resource == ResourceKind::Stamina ? m_game.self.stamina :
                                                                                                                                      1e9;
                    usable = known && have + 1e-6 >= a->cost && hasWeaponFor(m_game.inv, m_content.items, a->weapon);
                    if (!known) desc += "\n(You don't know this ability.)";
                    cdLeft = abilityCooldownLeft(*a);
                    if (auto cd = m_game.cooldowns.find(h); cd != m_game.cooldowns.end() && cd->second.until > m_frameTime) cdTotal = cd->second.total;
                    if (cdTotal <= 0.0 || (a->globalCooldown && m_game.gcdUntil - m_frameTime >= cdLeft - 1e-6)) cdTotal = m_content.combat.progression().globalCooldown;
                }
            const bool armed = slot.kind == BarKind::Item && m_game.armedItem == slot.id;
            dl->AddRectFilled(p0, p1, IM_COL32(18, 18, 22, 210), 5.0f);
            if (color)
            {
                const float in = 5.0f;
                dl->AddRectFilled({p0.x + in, p0.y + in}, {p1.x - in, p1.y - in}, toImColor(color, usable ? 1.0f : 0.35f), 4.0f);
                // Initials of the name, like the inventory swatches.
                std::string abbr;
                for (size_t k = 0; k < name.size() && abbr.size() < 2; ++k)
                    if (k == 0 || name[k - 1] == ' ') abbr += name[k];
                const ImVec2 ts = ImGui::CalcTextSize(abbr.c_str());
                dl->AddText({p0.x + (s - ts.x) * 0.5f, p0.y + (s - ts.y) * 0.5f}, usable ? IM_COL32(255, 255, 255, 235) : IM_COL32(170, 170, 170, 160), abbr.c_str());
            }
            dl->AddRect(p0, p1, armed ? IM_COL32(120, 255, 140, 255) : hovered ? IM_COL32(255, 220, 120, 255) :
                                                                                 IM_COL32(100, 100, 112, 220),
                5.0f, 0, armed ? 2.5f : 1.0f);
            if (cdLeft > 0.0 && cdTotal > 0.0)
            { // cooldown: a dark curtain that lifts, and the seconds left
                const float k = static_cast<float>(std::clamp(cdLeft / cdTotal, 0.0, 1.0));
                dl->AddRectFilled({p0.x + 2, p0.y + 2 + (s - 4) * (1.0f - k)}, {p1.x - 2, p1.y - 2}, IM_COL32(0, 0, 0, 170), 4.0f);
                if (cdLeft >= 1.0)
                {
                    const std::string n = std::to_string(static_cast<int>(std::ceil(cdLeft)));
                    const ImVec2 ts = ImGui::CalcTextSize(n.c_str());
                    dl->AddText({p0.x + (s - ts.x) * 0.5f, p1.y - ts.y - 3}, IM_COL32(255, 240, 200, 255), n.c_str());
                }
            }
            dl->AddText({p0.x + 3, p0.y + 1}, IM_COL32(210, 210, 210, 220), kBarKeys[i]);
            if (slot.kind == BarKind::Item)
            {
                const std::string n = std::to_string(count);
                dl->AddText({p1.x - ImGui::CalcTextSize(n.c_str()).x - 3, p1.y - 16}, count ? IM_COL32(255, 255, 255, 255) : IM_COL32(255, 110, 100, 255), n.c_str());
            }

            // Drag between buttons to swap; drop actions (Actions window) or placeables (inventory) on it.
            if (slot.kind != BarKind::Empty && ImGui::BeginDragDropSource())
            {
                ImGui::SetDragDropPayload("BQ_BAR", &i, sizeof(int));
                ImGui::TextUnformatted(name.c_str());
                ImGui::EndDragDropSource();
            }
            if (ImGui::BeginDragDropTarget())
            {
                if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("BQ_BAR"))
                {
                    const int from = *static_cast<const int*>(pl->Data);
                    if (from != i) sendAction(net::ActionKind::SwapBarSlots, {from, i});
                }
                else if (const ImGuiPayload* pa = ImGui::AcceptDragDropPayload("BQ_ACTION"))
                {
                    setBarSlot(i, BarKind::Action, static_cast<const char*>(pa->Data));
                }
                else if (const ImGuiPayload* pb = ImGui::AcceptDragDropPayload("BQ_ABILITY"))
                {
                    setBarSlot(i, BarKind::Ability, static_cast<const char*>(pb->Data));
                }
                else if (const ImGuiPayload* pi = ImGui::AcceptDragDropPayload("BQ_SLOT"))
                {
                    const int from = *static_cast<const int*>(pi->Data);
                    const auto* st = Inventory::valid(from) ? std::get_if<ItemStack>(&m_game.inv.at(from)) : nullptr;
                    const StackItemDef* d = st ? m_content.items.item(st->item) : nullptr;
                    if (d && d->category == ItemCategory::Prop) setBarSlot(i, BarKind::Item, d->id);
                    else toast("Only placeable items go on the action bar", true);
                }
                ImGui::EndDragDropTarget();
            }
            if (hovered && !name.empty())
            {
                ImGui::BeginTooltip();
                ImGui::TextColored({1.0f, 0.86f, 0.5f, 1.0f}, "%s  [%s]", name.c_str(), kBarKeys[i]);
                if (slot.kind == BarKind::Item) ImGui::Text("%u in your bags", count);
                ImGui::TextWrapped("%s", desc.c_str());
                ImGui::TextDisabled("Drag to move, right click to clear. K: all actions");
                ImGui::EndTooltip();
            }
            else if (hovered)
            {
                ImGui::SetTooltip("Empty: drag an action here (K) or a placeable from the inventory (I)");
            }
            ImGui::PopID();
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}

void ClientApp::drawActionsWindow()
{
    if (!m_game.showActions) return;
    ImGui::SetNextWindowPos({ImGui::GetIO().DisplaySize.x * 0.5f - 230.0f, 80.0f}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({460, 0}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Actions (K)", &m_game.showActions))
    {
        ImGui::End();
        return;
    }
    ImGui::TextDisabled("Drag onto the bar, or click to add to the first empty button.");
    auto firstFree = [&]
    {
        for (int i = 0; m_game.bar && i < kActionBarSlots; ++i)
            if ((*m_game.bar)[static_cast<size_t>(i)].kind == BarKind::Empty) return i;
        return -1;
    };
    if (m_game.character && !m_game.character->abilities.empty())
    {
        ImGui::SeparatorText("Abilities");
        for (u32 h : m_game.character->abilities)
        {
            const AbilityDef* a = m_content.combat.abilityByHash(h);
            if (!a) continue;
            ImGui::PushID(a->id.c_str());
            ImGui::PushStyleColor(ImGuiCol_Button, toImColor(a->color, 0.85f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, toImColor(a->color, 1.1f));
            if (ImGui::Button(a->name.c_str(), {130, 32}))
            {
                if (const int free = firstFree(); free >= 0) setBarSlot(free, BarKind::Ability, a->id);
                else toast("The action bar is full: right click a button to clear it", true);
            }
            ImGui::PopStyleColor(2);
            if (ImGui::BeginDragDropSource())
            {
                ImGui::SetDragDropPayload("BQ_ABILITY", a->id.c_str(), a->id.size() + 1);
                ImGui::TextUnformatted(a->name.c_str());
                ImGui::EndDragDropSource();
            }
            ImGui::SameLine();
            ImGui::TextWrapped("%s", a->description.c_str());
            ImGui::PopID();
        }
    }
    ImGui::SeparatorText("Actions");
    for (const ActionDef& a : actionDefs())
    {
        ImGui::PushID(a.id);
        ImGui::PushStyleColor(ImGuiCol_Button, toImColor(a.color, 0.85f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, toImColor(a.color, 1.1f));
        if (ImGui::Button(a.name, {110, 32}) && m_game.bar)
        {
            int free = -1;
            for (int i = 0; i < kActionBarSlots && free < 0; ++i)
                if ((*m_game.bar)[static_cast<size_t>(i)].kind == BarKind::Empty) free = i;
            if (free >= 0) setBarSlot(free, BarKind::Action, a.id);
            else toast("The action bar is full: right click a button to clear it", true);
        }
        ImGui::PopStyleColor(2);
        if (ImGui::BeginDragDropSource())
        {
            ImGui::SetDragDropPayload("BQ_ACTION", a.id, std::strlen(a.id) + 1);
            ImGui::TextUnformatted(a.name);
            ImGui::EndDragDropSource();
        }
        ImGui::SameLine();
        ImGui::TextWrapped("%s", a.description);
        ImGui::PopID();
    }
    ImGui::End();
}

} // namespace bq::client
