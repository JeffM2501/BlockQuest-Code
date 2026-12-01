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
#include <cmath>
#include <set>

namespace bq::client {

namespace {

constexpr double kToastSeconds = 4.0;
constexpr int kHotbarSlots = 9; // the bag's first row (keys 1-9)
constexpr i32 kStationReach = 4; // matches the server
const char* const kStations[] = {"workbench", "forge", "runeforge"};

ImU32 toImColor(u32 rgba, float shade = 1.0f, u8 alpha = 255) {
    auto c = [&](int shift) { return static_cast<u8>(std::clamp(static_cast<float>((rgba >> shift) & 0xFF) * shade, 0.0f, 255.0f)); };
    return IM_COL32(c(24), c(16), c(8), alpha);
}

std::string statLabel(const std::string& key) {
    std::string s = key;
    std::replace(s.begin(), s.end(), '_', ' ');
    if (!s.empty()) s[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));
    return s;
}

std::string formatStat(double v) {
    char buf[32];
    if (std::abs(v - std::round(v)) < 1e-4) std::snprintf(buf, sizeof buf, "%.0f", v);
    else std::snprintf(buf, sizeof buf, "%.2f", v);
    return buf;
}

void statLines(std::vector<std::string>& out, const StatMap& s, const char* prefix = "  ") {
    for (const auto& [k, v] : s)
        if (std::abs(v) > 1e-6) out.push_back(prefix + statLabel(k) + ": " + (v > 0 ? "+" : "") + formatStat(v));
}

} // namespace

// ---- setup / messages ---------------------------------------------------------------------------

void ClientApp::initGameplayClient() {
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

bool ClientApp::handleGameplayMessage(net::MessageType type, const net::Packet& p) {
    switch (type) {
        case net::MessageType::InventoryState:
        case net::MessageType::InventoryDelta:
            if (auto u = net::decodeInventoryUpdate(p)) {
                if (u->full) m_game.inv = Inventory{};
                for (auto& s : u->slots) m_game.inv.set(s.ref, std::move(s.content));
                m_game.inv.takeDirty();
                m_game.haveInventory = true;
            }
            return true;
        case net::MessageType::PlayerStats:
            if (auto s = net::decodePlayerStats(p)) {
                m_game.stats.clear();
                for (const auto& [k, v] : s->stats) m_game.stats[k] = v;
                const auto stat = [&](const char* k, double d) { auto it = m_game.stats.find(k); return it == m_game.stats.end() ? d : it->second; };
                // Prediction must move exactly like the server: same stat-scaled params.
                m_params = sim::scaledParams(m_baseParams, static_cast<float>(stat("move_speed", 1.0)), static_cast<float>(stat("jump_power", 1.0)));
            }
            return true;
        case net::MessageType::ActionResult:
            if (auto r = net::decodeActionResult(p)) {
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
        case net::MessageType::GatherProgress:
            if (auto g = net::decodeGatherProgress(p)) {
                if (g->state == net::GatherState::Active) {
                    m_game.gather = *g;
                    m_game.gatherStart = ImGui::GetTime();
                }
                else {
                    m_game.gather.reset();
                    if (!g->message.empty()) toast(g->message, g->state == net::GatherState::Cancelled);
                }
            }
            return true;
        default: return false;
    }
}

u32 ClientApp::sendAction(net::ActionKind kind, std::vector<i32> ints, std::vector<std::string> strs) {
    if (!m_online) {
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

void ClientApp::toast(std::string text, bool error) {
    m_game.toasts.push_back({std::move(text), ImGui::GetTime() + kToastSeconds, error});
    while (m_game.toasts.size() > 6) m_game.toasts.pop_front();
}

void ClientApp::onGameplayKey(int key) {
    if (key >= SDLK_1 && key <= SDLK_9) {
        m_game.hotbar = key - SDLK_1;
        return;
    }
    if (key == SDLK_E) {
        if (!m_game.target) return;
        const auto& t = *m_game.target;
        const BlockDef& def = m_content.blockRegistry.def(t.voxel.material());
        if (def.loot) sendAction(net::ActionKind::UseBlock, {t.cell.x, t.cell.y, t.cell.z});
        else if (def.gather) {
            sendAction(net::ActionKind::GatherStart, {t.cell.x, t.cell.y, t.cell.z});
            m_game.holdingUse = true;
        }
        return;
    }
    if (key == SDLK_X && m_game.target) {
        sendAction(net::ActionKind::PickupProp, {m_game.target->cell.x, m_game.target->cell.y, m_game.target->cell.z});
        return;
    }
    if (key == SDLK_I) {
        m_game.showInventory = !m_game.showInventory;
        if (m_game.showInventory) setMouseLook(false);
    } else if (key == SDLK_C) {
        m_game.showCrafting = !m_game.showCrafting;
        if (m_game.showCrafting) setMouseLook(false);
    }
}

void ClientApp::onGameplayKeyUp(int key) {
    if (key == SDLK_E && m_game.holdingUse) {
        m_game.holdingUse = false;
        if (m_game.gather) sendAction(net::ActionKind::GatherStop);
        m_game.gather.reset();
    }
}

void ClientApp::onGameplayMouse(int button) {
    // Left click in the world places the selected hotbar prop against the targeted face (the
    // block under the crosshair). Clicks with anything else selected do nothing.
    if (button != SDL_BUTTON_LEFT || !m_game.target || !m_game.haveInventory) return;
    const auto* st = std::get_if<ItemStack>(&m_game.inv.at(m_game.hotbar));
    const StackItemDef* d = st ? m_content.items.item(st->item) : nullptr;
    if (!d || d->category != ItemCategory::Prop) return;
    const glm::ivec3 at = m_game.target->cell + m_game.target->normal;
    sendAction(net::ActionKind::PlaceProp, {m_game.hotbar, at.x, at.y, at.z});
}

void ClientApp::updateInteraction(double) {
    m_game.target.reset();
    if (!m_online) return;
    m_game.target = targetRay(5.5f);
    // Looking away from the node while holding E cancels the gather.
    if (m_game.holdingUse && m_game.gather &&
        (!m_game.target || m_game.target->cell != glm::ivec3(m_game.gather->x, m_game.gather->y, m_game.gather->z))) {
        sendAction(net::ActionKind::GatherStop);
        m_game.gather.reset();
        m_game.holdingUse = false;
    }
}

bool ClientApp::stationNearby(const std::string& block) const {
    if (block.empty()) return true;
    return std::find(m_game.nearbyStations.begin(), m_game.nearbyStations.end(), block) != m_game.nearbyStations.end();
}

// ---- item descriptions ----------------------------------------------------------------------------

std::vector<std::string> ClientApp::describeSlot(const SlotContent& c) {
    const ItemDatabase& db = m_content.items;
    std::vector<std::string> out;
    if (const auto* s = std::get_if<ItemStack>(&c)) {
        out.push_back(db.displayName(s->item, s->variant) + (s->count > 1 ? "  x" + std::to_string(s->count) : ""));
        if (const PartDef* part = db.part(s->item)) {
            const MaterialDef* m = db.material(s->variant);
            out.push_back("Part" + (m ? " - " + m->name + " (tier " + std::to_string(m->tier) + ")" : std::string()));
            StatMap st;
            for (const auto& [k, v] : part->stats) st[k] += v * (m ? m->multiplier : 1.0);
            if (m)
                for (const auto& [k, v] : m->bonus) st[k] += v;
            statLines(out, st);
        } else if (const StackItemDef* d = db.item(s->item)) {
            static const char* kCats[] = {"Material", "Refined material", "Rune", "Placeable", "Item"};
            out.push_back(kCats[static_cast<int>(d->category)]);
            if (const MaterialDef* m = db.materialForItem(d->id)) out.push_back("  Crafting material: " + m->name + " (tier " + std::to_string(m->tier) + ")");
            if (const AffixDef* a = db.affix(d->affix)) {
                out.push_back("  Applies \"" + a->name + "\" at a runeforge");
                statLines(out, a->flat, "    ");
                for (const auto& [k, v] : a->percent) out.push_back("    " + statLabel(k) + ": +" + formatStat(v * 100.0) + "%");
                if (m_uiScripts && !a->script.empty())
                    for (auto& line : m_uiScripts->callHookStrings(a->script, "tooltip", {})) out.push_back("    " + line);
            }
            if (d->category == ItemCategory::Prop) out.push_back("  Place it from the hotbar (1-9)");
        }
    } else if (const auto* g = std::get_if<GearInstance>(&c)) {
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
        for (const auto& a : g->affixes) {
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

void ClientApp::drawItemSlot(int ref, float size) {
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
    if (const auto* s = std::get_if<ItemStack>(&c)) {
        if (const MaterialDef* m = db.material(s->variant)) color = m->color;
        else if (const StackItemDef* d = db.item(s->item)) color = d->color;
        label = db.displayName(s->item, s->variant);
        count = s->count;
    } else if (const auto* g = std::get_if<GearInstance>(&c)) {
        if (!g->parts.empty())
            if (const MaterialDef* m = db.material(g->parts.front().material)) color = m->color;
        const GearDef* gd = db.gear(g->gear);
        label = gd ? gd->name : g->gear;
        if (!g->affixes.empty()) dl->AddRect({p0.x + 2, p0.y + 2}, {p1.x - 2, p1.y - 2}, IM_COL32(150, 200, 255, 200), 4.0f, 0, 2.0f);
        if (g->upgrade > 0) {
            const std::string up = "+" + std::to_string(g->upgrade);
            dl->AddText({p1.x - ImGui::CalcTextSize(up.c_str()).x - 3, p0.y + 2}, IM_COL32(255, 230, 120, 255), up.c_str());
        }
    } else if (Inventory::isEquip(ref)) {
        const char* n = equipSlotName(ref - kEquipBase);
        dl->AddText({p0.x + 4, p0.y + size * 0.5f - 7}, IM_COL32(120, 120, 140, 255), n);
    }
    // Colour swatch with two letters of the name.
    auto swatch = [&](ImDrawList* d, ImVec2 a, ImVec2 b) {
        const float in = size * 0.18f;
        d->AddRectFilled({a.x + in, a.y + in}, {b.x - in, b.y - in}, toImColor(color), 3.0f);
        std::string abbr;
        for (size_t i = 0; i < label.size() && abbr.size() < 2; ++i)
            if (i == 0 || label[i - 1] == ' ') abbr += label[i];
        d->AddText({a.x + in + 3, a.y + in + 2}, IM_COL32(0, 0, 0, 200), abbr.c_str());
    };
    if (color) swatch(dl, p0, p1);
    if (count > 1) {
        const std::string n = std::to_string(count);
        dl->AddText({p1.x - ImGui::CalcTextSize(n.c_str()).x - 3, p1.y - 16}, IM_COL32(255, 255, 255, 255), n.c_str());
    }

    // Drag and drop: bag <-> bag moves (shift = half), gear onto equipment equips.
    if (!std::holds_alternative<std::monostate>(c) && ImGui::BeginDragDropSource()) {
        ImGui::SetDragDropPayload("BQ_SLOT", &ref, sizeof(int));
        // Preview of the dragged item next to the cursor.
        const ImVec2 q0 = ImGui::GetCursorScreenPos();
        ImGui::Dummy({size, size});
        if (color) swatch(ImGui::GetWindowDrawList(), q0, {q0.x + size, q0.y + size});
        ImGui::SameLine();
        ImGui::TextUnformatted(count > 1 ? (label + " x" + std::to_string(count)).c_str() : label.c_str());
        ImGui::EndDragDropSource();
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("BQ_SLOT")) {
            const int from = *static_cast<const int*>(pl->Data);
            if (Inventory::isBag(from) && Inventory::isBag(ref)) {
                u32 n = 0;
                if (ImGui::GetIO().KeyShift)
                    if (const auto* s = std::get_if<ItemStack>(&m_game.inv.at(from))) n = std::max<u32>(1, s->count / 2);
                sendAction(net::ActionKind::Move, {from, ref, static_cast<i32>(n)});
            } else if (Inventory::isBag(from) && Inventory::isEquip(ref)) {
                sendAction(net::ActionKind::Equip, {from});
            } else if (Inventory::isEquip(from) && Inventory::isBag(ref)) {
                sendAction(net::ActionKind::Unequip, {from});
            }
        }
        ImGui::EndDragDropTarget();
    }
    // Right click: context menu (hotbar shortcuts, equip / unequip, split).
    const bool filled = !std::holds_alternative<std::monostate>(c);
    if (hovered && filled && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup("slot_menu");
    if (ImGui::BeginPopup("slot_menu")) {
        ImGui::TextColored({1.0f, 0.86f, 0.5f, 1.0f}, "%s", label.c_str());
        ImGui::Separator();
        auto firstEmpty = [&](int from, int to) {
            for (int i = from; i < to; ++i)
                if (std::holds_alternative<std::monostate>(m_game.inv.at(i))) return i;
            return -1;
        };
        auto hotbarName = [&](int i) {
            const SlotContent& h = m_game.inv.at(i);
            if (const auto* s = std::get_if<ItemStack>(&h)) return db.displayName(s->item, s->variant);
            if (const auto* g = std::get_if<GearInstance>(&h)) {
                const GearDef* gd = db.gear(g->gear);
                return gd ? gd->name : g->gear;
            }
            return std::string("empty");
        };
        if (Inventory::isEquip(ref)) {
            if (ImGui::MenuItem("Unequip")) sendAction(net::ActionKind::Unequip, {ref});
        } else {
            const bool inHotbar = ref < kHotbarSlots;
            if (inHotbar && ImGui::MenuItem("Select")) m_game.hotbar = ref;
            if (!inHotbar) {
                const int free = firstEmpty(0, kHotbarSlots);
                if (ImGui::MenuItem("Add to hotbar", nullptr, false, free >= 0)) sendAction(net::ActionKind::Move, {ref, free, 0});
            }
            if (ImGui::BeginMenu(inHotbar ? "Move to hotbar slot" : "Put in hotbar slot")) {
                for (int i = 0; i < kHotbarSlots; ++i) {
                    if (i == ref) continue;
                    const std::string item = std::to_string(i + 1) + ": " + hotbarName(i);
                    if (ImGui::MenuItem(item.c_str())) sendAction(net::ActionKind::Move, {ref, i, 0}); // swaps with what's there
                }
                ImGui::EndMenu();
            }
            if (inHotbar) {
                const int free = firstEmpty(kHotbarSlots, kInventorySlots);
                if (ImGui::MenuItem("Move to bag", nullptr, false, free >= 0)) sendAction(net::ActionKind::Move, {ref, free, 0});
            }
            if (std::holds_alternative<GearInstance>(c) && ImGui::MenuItem("Equip")) sendAction(net::ActionKind::Equip, {ref});
            if (count > 1) {
                const int free = firstEmpty(0, kInventorySlots);
                if (ImGui::MenuItem("Split stack", nullptr, false, free >= 0))
                    sendAction(net::ActionKind::Move, {ref, free, static_cast<i32>(count / 2)});
            }
        }
        ImGui::EndPopup();
    }
    if (hovered && filled && !ImGui::IsPopupOpen("slot_menu")) {
        ImGui::BeginTooltip();
        const auto lines = describeSlot(c);
        for (size_t i = 0; i < lines.size(); ++i) {
            if (i == 0) ImGui::TextColored({1.0f, 0.86f, 0.5f, 1.0f}, "%s", lines[i].c_str());
            else ImGui::TextUnformatted(lines[i].c_str());
        }
        ImGui::TextDisabled("Right click: menu   Drag to move, shift-drag to split");
        ImGui::EndTooltip();
    }
    ImGui::PopID();
}

// ---- windows --------------------------------------------------------------------------------------

void ClientApp::drawInventoryWindow() {
    if (!m_game.showInventory) return;
    ImGui::SetNextWindowPos({ImGui::GetIO().DisplaySize.x - 800.0f, 60.0f}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({780, 500}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Inventory (I)", &m_game.showInventory)) {
        ImGui::End();
        return;
    }
    if (!m_online || !m_game.haveInventory) {
        ImGui::TextDisabled(m_online ? "Waiting for the server..." : "Inventory needs a server connection.");
        ImGui::End();
        return;
    }
    const float slot = 44.0f;
    ImGui::BeginChild("doll", {3 * slot + 2 * ImGui::GetStyle().ItemSpacing.x + 90.0f, 0.0f});
    ImGui::SeparatorText("Equipment");
    // Paper doll: 3 columns x 3 rows.
    const int layout[3][3] = {{8, 2, 6}, {0, 3, 1}, {7, 4, 5}}; // amulet helm ring1 / weapon chest offhand / ring2 legs boots
    for (const auto& row : layout) {
        for (int i = 0; i < 3; ++i) {
            if (i) ImGui::SameLine();
            drawItemSlot(kEquipBase + row[i], slot);
        }
    }
    ImGui::SeparatorText("Stats");
    const StatMap& base = m_content.config.playerStats;
    if (ImGui::BeginTable("stats", 3, ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("Stat");
        ImGui::TableSetupColumn("Base");
        ImGui::TableSetupColumn("Final");
        ImGui::TableHeadersRow();
        for (const auto& [k, v] : m_game.stats) {
            const double b = base.contains(k) ? base.at(k) : 0.0;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(statLabel(k).c_str());
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", formatStat(b).c_str());
            ImGui::TableNextColumn();
            const ImVec4 col = v > b + 1e-6 ? ImVec4{0.5f, 1.0f, 0.5f, 1.0f} : v < b - 1e-6 ? ImVec4{1.0f, 0.5f, 0.5f, 1.0f} : ImVec4{1, 1, 1, 1};
            ImGui::TextColored(col, "%s", formatStat(v).c_str());
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();
    ImGui::SameLine(0.0f, 16.0f);
    ImGui::BeginChild("bag", {0.0f, 0.0f});
    ImGui::SeparatorText("Bag");
    for (int i = 0; i < kInventorySlots; ++i) {
        if (i % 9) ImGui::SameLine();
        drawItemSlot(i, slot);
    }
    ImGui::Spacing();
    ImGui::TextDisabled("Hotbar = top row (keys 1-9). Drop onto the bin to discard.");
    ImGui::Button("Discard (drop here)", {200, 28});
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("BQ_SLOT")) sendAction(net::ActionKind::Discard, {*static_cast<const int*>(pl->Data), 0});
        ImGui::EndDragDropTarget();
    }
    ImGui::EndChild();
    ImGui::End();
}

void ClientApp::drawCraftingWindow() {
    if (!m_game.showCrafting) return;
    const ItemDatabase& db = m_content.items;
    ImGui::SetNextWindowPos({20.0f, 60.0f}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({560, 480}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Crafting (C)", &m_game.showCrafting)) {
        ImGui::End();
        return;
    }
    if (!m_online || !m_game.haveInventory) {
        ImGui::TextDisabled("Crafting needs a server connection.");
        ImGui::End();
        return;
    }
    std::string stations;
    for (const auto& s : m_game.nearbyStations) stations += (stations.empty() ? "" : ", ") + s;
    ImGui::Text("Nearby stations: %s", stations.empty() ? "none (hand crafting only)" : stations.c_str());
    const Inventory& inv = m_game.inv;
    auto have = [&](const std::string& item, u32 n) { return inv.count(item) >= n; };
    auto needLine = [&](const std::string& item, u32 n) {
        const bool ok = have(item, n);
        ImGui::TextColored(ok ? ImVec4{0.7f, 1.0f, 0.7f, 1.0f} : ImVec4{1.0f, 0.45f, 0.45f, 1.0f}, "  %u x %s (have %u)", n,
                           db.displayName(item).c_str(), inv.count(item));
        return ok;
    };
    auto gearChoices = [&]() {
        std::vector<int> refs;
        for (int i = 0; i < kEquipSlots; ++i)
            if (inv.gearAt(kEquipBase + i)) refs.push_back(kEquipBase + i);
        for (int i = 0; i < kInventorySlots; ++i)
            if (inv.gearAt(i)) refs.push_back(i);
        return refs;
    };
    auto gearName = [&](int ref) {
        const auto lines = describeSlot(inv.at(ref));
        return (lines.empty() ? std::string("?") : lines[0]) + (Inventory::isEquip(ref) ? " (equipped)" : "");
    };

    if (ImGui::BeginTabBar("craft")) {
        if (ImGui::BeginTabItem("Refine")) {
            for (const auto& r : db.recipes()) {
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
                if (!station) { ImGui::SameLine(); ImGui::TextDisabled("needs a %s nearby", r.station.c_str()); }
                ImGui::PopID();
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Parts")) {
            if (m_game.partId.empty() && !db.parts().empty()) m_game.partId = db.parts().front().id;
            const PartDef* part = db.part(m_game.partId);
            if (ImGui::BeginCombo("Part", part ? part->name.c_str() : "-")) {
                for (const auto& p : db.parts())
                    if (ImGui::Selectable(p.name.c_str(), p.id == m_game.partId)) m_game.partId = p.id;
                ImGui::EndCombo();
            }
            part = db.part(m_game.partId);
            if (part) {
                const MaterialDef* mat = db.material(m_game.materialId);
                if (mat && !part->accepts(mat->category)) mat = nullptr;
                if (ImGui::BeginCombo("Material", mat ? mat->name.c_str() : "-")) {
                    for (const auto& m : db.materials())
                        if (part->accepts(m.category) && ImGui::Selectable((m.name + "  (tier " + std::to_string(m.tier) + ")").c_str(), mat && m.id == mat->id))
                            m_game.materialId = m.id;
                    ImGui::EndCombo();
                }
                mat = db.material(m_game.materialId);
                if (mat && part->accepts(mat->category)) {
                    const auto lines = describeSlot(ItemStack{part->id, mat->id, 1});
                    for (size_t i = 1; i < lines.size(); ++i) ImGui::TextUnformatted(lines[i].c_str());
                    ImGui::Text("Costs:");
                    const bool ok = needLine(mat->item, static_cast<u32>(part->cost)) && stationNearby("workbench");
                    ImGui::BeginDisabled(!ok);
                    if (ImGui::Button("Craft part")) sendAction(net::ActionKind::CraftPart, {}, {part->id, mat->id});
                    ImGui::EndDisabled();
                    if (!stationNearby("workbench")) { ImGui::SameLine(); ImGui::TextDisabled("needs a workbench nearby"); }
                }
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Assemble")) {
            if (m_game.gearId.empty() && !db.gearTemplates().empty()) m_game.gearId = db.gearTemplates().front().id;
            const GearDef* gd = db.gear(m_game.gearId);
            if (ImGui::BeginCombo("Gear", gd ? gd->name.c_str() : "-")) {
                for (const auto& g : db.gearTemplates())
                    if (ImGui::Selectable((g.name + "  (" + equipSlotName(equipIndexFor(g.slot)) + ")").c_str(), g.id == m_game.gearId)) {
                        m_game.gearId = g.id;
                        m_game.assembleSlots.clear();
                    }
                ImGui::EndCombo();
            }
            gd = db.gear(m_game.gearId);
            if (gd) {
                m_game.assembleSlots.resize(gd->parts.size(), -1);
                GearInstance preview;
                preview.gear = gd->id;
                bool ok = stationNearby("workbench");
                for (size_t i = 0; i < gd->parts.size(); ++i) {
                    const auto& ps = gd->parts[i];
                    int& sel = m_game.assembleSlots[i];
                    const auto* cur = Inventory::isBag(sel) ? std::get_if<ItemStack>(&inv.at(sel)) : nullptr;
                    if (cur && std::find(ps.accepts.begin(), ps.accepts.end(), cur->item) == ps.accepts.end()) { sel = -1; cur = nullptr; }
                    const std::string shown = cur ? db.displayName(cur->item, cur->variant) : (ps.optional ? "(none - optional)" : "(choose)");
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::BeginCombo(statLabel(ps.name).c_str(), shown.c_str())) {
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
                if (!stationNearby("workbench")) { ImGui::SameLine(); ImGui::TextDisabled("needs a workbench nearby"); }
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Upgrade")) {
            const auto refs = gearChoices();
            if (refs.empty()) ImGui::TextDisabled("No gear to upgrade.");
            for (int ref : refs)
                if (ImGui::Selectable(gearName(ref).c_str(), m_game.selectedGear == ref)) m_game.selectedGear = ref;
            if (const GearInstance* g = inv.gearAt(m_game.selectedGear)) {
                ImGui::Separator();
                const MaterialDef* m = g->parts.empty() ? nullptr : db.material(g->parts.front().material);
                if (g->upgrade >= kMaxUpgrade) ImGui::TextDisabled("Fully upgraded (+%d).", kMaxUpgrade);
                else if (m && !m->item.empty()) {
                    ImGui::Text("+%d -> +%d (stats x%.2f -> x%.2f) costs:", g->upgrade, g->upgrade + 1, 1.0 + 0.08 * g->upgrade, 1.0 + 0.08 * (g->upgrade + 1));
                    const bool ok = needLine(m->item, upgradeCost(*g)) && stationNearby("forge");
                    ImGui::BeginDisabled(!ok);
                    if (ImGui::Button("Upgrade")) sendAction(net::ActionKind::Upgrade, {m_game.selectedGear});
                    ImGui::EndDisabled();
                    if (!stationNearby("forge")) { ImGui::SameLine(); ImGui::TextDisabled("needs a forge nearby"); }
                }
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Affix")) {
            const auto refs = gearChoices();
            ImGui::TextDisabled("Gear (max %d affixes):", kMaxAffixes);
            for (int ref : refs)
                if (ImGui::Selectable(gearName(ref).c_str(), m_game.selectedGear == ref)) m_game.selectedGear = ref;
            ImGui::TextDisabled("Rune:");
            bool anyRune = false;
            for (int b = 0; b < kInventorySlots; ++b) {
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
            if (!stationNearby("runeforge")) { ImGui::SameLine(); ImGui::TextDisabled("needs a runeforge nearby"); }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

void ClientApp::drawGameplayHud(const FrameView& view) {
    const double now = ImGui::GetTime();
    updateInteraction(now);
    // Nearby stations (client-side scan of streamed voxels; the server re-checks).
    if (m_online && now >= m_game.nextStationScan) {
        m_game.nextStationScan = now + 0.5;
        m_game.nearbyStations.clear();
        const glm::vec3 c = m_player.position + glm::vec3(0.0f, 1.0f, 0.0f);
        const i32 cx = floorToInt(c.x), cy = floorToInt(c.y), cz = floorToInt(c.z);
        for (const char* name : kStations) {
            const auto id = m_content.blockRegistry.find(name);
            if (!id) continue;
            bool found = false;
            for (i32 y = cy - kStationReach; y <= cy + kStationReach && !found; ++y)
                for (i32 z = cz - kStationReach; z <= cz + kStationReach && !found; ++z)
                    for (i32 x = cx - kStationReach; x <= cx + kStationReach && !found; ++x)
                        found = m_world->voxelAt(x, y, z).material() == *id;
            if (found) m_game.nearbyStations.push_back(name);
        }
    }
    if (m_uiScripts) m_uiScripts->pollHotReload();

    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    // Toasts, bottom-left upward.
    while (!m_game.toasts.empty() && m_game.toasts.front().until < now) m_game.toasts.pop_front();
    float y = ds.y - 120.0f;
    for (auto it = m_game.toasts.rbegin(); it != m_game.toasts.rend(); ++it) {
        const float a = static_cast<float>(std::clamp(it->until - now, 0.0, 1.0));
        const ImVec2 ts = ImGui::CalcTextSize(it->text.c_str());
        dl->AddRectFilled({16, y - 4}, {28 + ts.x, y + ts.y + 4}, IM_COL32(0, 0, 0, static_cast<int>(150 * a)), 4.0f);
        dl->AddText({22, y}, it->error ? IM_COL32(255, 120, 110, static_cast<int>(255 * a)) : IM_COL32(230, 240, 255, static_cast<int>(255 * a)), it->text.c_str());
        y -= ts.y + 12.0f;
    }
    // Target outline (and the ghost cell when a prop is selected) + interaction hint.
    if (m_game.target) {
        auto outline = [&](glm::ivec3 c, ImU32 col) {
            ImVec2 pts[8];
            for (int i = 0; i < 8; ++i) {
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
        const auto* st = m_game.haveInventory ? std::get_if<ItemStack>(&m_game.inv.at(m_game.hotbar)) : nullptr;
        const StackItemDef* sel = st ? m_content.items.item(st->item) : nullptr;
        const bool placing = sel && sel->category == ItemCategory::Prop;
        if (placing) {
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
        if (placing) hint += std::string(hint.empty() ? "" : "   ") + "Left click: place " + sel->name;
        if (!hint.empty()) {
            const ImVec2 ts = ImGui::CalcTextSize(hint.c_str());
            dl->AddText({ds.x * 0.5f - ts.x * 0.5f, ds.y * 0.5f + 18.0f}, IM_COL32(255, 255, 255, 220), hint.c_str());
        }
    }
    if (m_online) {
        dl->AddLine({ds.x * 0.5f - 6, ds.y * 0.5f}, {ds.x * 0.5f + 6, ds.y * 0.5f}, IM_COL32(255, 255, 255, 200), 1.5f);
        dl->AddLine({ds.x * 0.5f, ds.y * 0.5f - 6}, {ds.x * 0.5f, ds.y * 0.5f + 6}, IM_COL32(255, 255, 255, 200), 1.5f);
    }
    // Gather progress bar (animated locally from the server's duration).
    if (m_game.gather) {
        const float prog = m_game.gather->seconds > 0.0f ? static_cast<float>((now - m_game.gatherStart) / m_game.gather->seconds) : 0.0f;
        const float w = 240.0f, h = 14.0f, x = ds.x * 0.5f - w * 0.5f, by = ds.y * 0.5f + 40.0f;
        dl->AddRectFilled({x, by}, {x + w, by + h}, IM_COL32(0, 0, 0, 160), 3.0f);
        dl->AddRectFilled({x + 2, by + 2}, {x + 2 + (w - 4) * std::clamp(prog, 0.0f, 1.0f), by + h - 2}, IM_COL32(120, 220, 120, 230), 2.0f);
    }
    // Hotbar: the bag's first row.
    if (m_online && m_game.haveInventory) {
        const float s = 40.0f, gap = 4.0f, total = 9 * s + 8 * gap, x0 = ds.x * 0.5f - total * 0.5f, y0 = ds.y - s - 12.0f;
        for (int i = 0; i < 9; ++i) {
            const float x = x0 + static_cast<float>(i) * (s + gap);
            dl->AddRectFilled({x, y0}, {x + s, y0 + s}, IM_COL32(20, 20, 24, 170), 4.0f);
            const bool selected = i == m_game.hotbar;
            dl->AddRect({x, y0}, {x + s, y0 + s}, selected ? IM_COL32(255, 220, 120, 255) : IM_COL32(110, 110, 120, 200), 4.0f, 0, selected ? 2.5f : 1.0f);
            const SlotContent& c = m_game.inv.at(i);
            u32 color = 0, count = 0;
            if (const auto* st = std::get_if<ItemStack>(&c)) {
                if (const MaterialDef* m = m_content.items.material(st->variant)) color = m->color;
                else if (const StackItemDef* d = m_content.items.item(st->item)) color = d->color;
                count = st->count;
            } else if (const auto* g = std::get_if<GearInstance>(&c); g && !g->parts.empty()) {
                if (const MaterialDef* m = m_content.items.material(g->parts.front().material)) color = m->color;
            }
            if (color) dl->AddRectFilled({x + 8, y0 + 8}, {x + s - 8, y0 + s - 8}, toImColor(color), 3.0f);
            const std::string key = std::to_string(i + 1);
            dl->AddText({x + 3, y0 + 1}, IM_COL32(200, 200, 200, 200), key.c_str());
            if (count > 1) {
                const std::string n = std::to_string(count);
                dl->AddText({x + s - ImGui::CalcTextSize(n.c_str()).x - 3, y0 + s - 16}, IM_COL32(255, 255, 255, 255), n.c_str());
            }
        }
    }
    drawInventoryWindow();
    drawCraftingWindow();
}

} // namespace bq::client
