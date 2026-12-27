// ClientApp, Stage 3 gameplay: the client's mirror of its inventory and stats, player actions,
// interaction, and the world-space HUD (block outline, station labels, crosshair). The screens are
// the game UI (ui/*.cpp). The server is authoritative: every change is a PlayerAction, and the
// client only shows what the server sent.
// See docs/ITEMS_AND_CRAFTING.md.
#include "ClientApp.h"
#include "GameText.h"

#include "bq/core/Log.h"
#include "bq/items/Crafting.h"
#include "bq/physics/VoxelCollision.h"
#include "bq/script/ScriptHost.h"
#include "bq/sim/PlayerSim.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <glm/vec4.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <format>
#include <set>

namespace bq::client
{

namespace
{

constexpr double kToastSeconds = 4.0;

constexpr i32 kStationReach = 4;       // matches the server
constexpr i32 kStationLabelRange = 16; // debug labels (F1 overlay) for stations this close
// Stations of the fixed crafting actions (part, assemble, upgrade, affix); the recipes add their own.
const char* const kActionStations[] = {"workbench", "forge", "runeforge"};
// Debug labels also mark these placeables, which are stations only when a recipe names them.
const char* const kLabelledProps[] = {"campfire", "lantern"};

ImU32 toImColor(u32 rgba, float shade = 1.0f, u8 alpha = 255)
{
    auto c = [&](int shift)
    { return static_cast<u8>(std::clamp(static_cast<float>((rgba >> shift) & 0xFF) * shade, 0.0f, 255.0f)); };
    return IM_COL32(c(24), c(16), c(8), alpha);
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
    // UI-only Lua: tooltip hooks of gear / affix / set bonus / keystone modules and scripts/client. Gameplay effects
    // (events, gather hooks) only ever run on the server.
    m_uiScripts = std::make_unique<script::ScriptHost>(m_assets.vfs);
    std::set<std::string> paths;
    for (const auto& g : m_content.items.gearTemplates())
        if (!g.script.empty()) paths.insert(g.script);
    for (const auto& a : m_content.items.affixes())
        if (!a.script.empty()) paths.insert(a.script);
    for (const auto& s : m_content.items.sets()) // Stage 14: set bonuses and keystone talents
        for (const auto& b : s.bonuses)
            if (!b.script.empty()) paths.insert(b.script);
    for (const auto& t : m_content.combat.talentTrees())
        for (const auto& br : t.branches)
            for (const auto& d : br.talents)
                if (!d.script.empty()) paths.insert(d.script);
    for (const auto& f : m_assets.vfs.list("assets:/scripts/client"))
        if (f.ends_with(".lua")) paths.insert(f);
    size_t ok = 0;
    for (const auto& p : paths) ok += m_uiScripts->loadScript(p) ? 1 : 0;
#if !defined(BQ_SHIPPING)
    m_uiScripts->enableHotReload("assets:/scripts", true);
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
                if (r->requestId != 0 && r->requestId == m_game.mailSendRequest)
                {
                    if (r->ok) onMailSent();
                    else m_game.mailSendRequest = 0;
                }
                if (auto it = m_game.pendingCraftAnim.find(r->requestId); it != m_game.pendingCraftAnim.end())
                {
                    std::string clip = std::move(it->second);
                    m_game.pendingCraftAnim.erase(it);
                    if (r->ok) animateCraft(clip);
                }
                if (!r->ok) toast(r->message.empty() ? "Can't do that" : r->message, true);
                else if (!r->message.empty()) toast(r->message);
            }
            return true;
        case net::MessageType::ServerMessage:
            if (auto m = net::decodeServerMessage(p))
            {
                if (m->banner) // Stage 16: a server announcement
                {
                    m_game.announcement = m->text;
                    m_game.announceUntil = m_frameTime + 10.0;
                    sfx("chat.whisper");
                }
                else toast(m->text);
            }
            return true;
        case net::MessageType::BlockUpdate:
            if (auto b = net::decodeBlockUpdate(p))
            {
                const Voxel before = m_world->voxelAt(b->x, b->y, b->z);
                const Voxel after{b->voxel};
                if (after.isEmpty() || after.material() == 0) vfxBlockBroken({b->x, b->y, b->z}, before);
                m_world->applyBlockUpdate(b->x, b->y, b->z, after);
            }
            return true;
        case net::MessageType::EntityAppearance:
            if (auto a = net::decodeEntityAppearance(p))
            {
                // Our own look from the server (the saved one, or the echo of an edit) is what the
                // body draws with: the Character window shows and edits the same one, not the
                // look the client made up before it heard from the server.
                if (a->look && m_net.welcome() && a->id == m_net.welcome()->entityId && a->look != m_serverSelfLook)
                {
                    m_serverSelfLook = a->look;
                    m_localLook = a->look;
                }
                m_game.appearances[a->id] = std::move(*a);
            }
            return true;
        case net::MessageType::ActionBarState:
            if (auto b = net::decodeActionBarState(p)) m_game.bar = b->bar;
            return true;
        case net::MessageType::FishingState:
            if (auto f = net::decodeFishingState(p))
            {
                if (f->phase != m_game.fishing.phase)
                {
                    m_game.fishingAt = m_frameTime;
                    if (f->phase == net::FishPhase::Bite) sfx("gather.done");
                }
                m_game.fishing = *f;
            }
            return true;
        case net::MessageType::GatherProgress:
            if (auto g = net::decodeGatherProgress(p))
            {
                if (g->state == net::GatherState::Active)
                {
                    m_game.gather = *g;
                    m_game.gatherStart = m_frameTime;
                }
                else
                {
                    m_game.gather.reset();
                    if (g->state == net::GatherState::Done) sfx("gather.done");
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
    m_game.toasts.push_back({std::move(text), m_frameTime + kToastSeconds, error});
    if (error) sfx("ui.error");
    while (m_game.toasts.size() > 6) m_game.toasts.pop_front();
}

bool ClientApp::onKeyPressed(u16 key, u8 mods)
{
    const auto a = m_settings.keys().find(key, mods);
    return a && runKeyAction(*a, key);
}

// False: it means nothing now (most windows need a server), so a developer key may have it.
bool ClientApp::runKeyAction(KeyAction a, u16 key)
{
    const auto toggle = [this](bool& shown)
    {
        shown = !shown;
        if (shown) setMouseLook(false);
        return true;
    };
    if (a >= KeyAction::Bar1 && a <= KeyAction::Bar12)
    {
        useBarSlot(static_cast<int>(a) - static_cast<int>(KeyAction::Bar1), key);
        return true;
    }
    switch (a)
    {
        case KeyAction::Camera: toggleCamera(); return true;
        case KeyAction::Dodge: m_game.dodgeQueued = true; return true;
        case KeyAction::Fly: toggleFly(); return true;
        case KeyAction::StatsStrip: setOption(Opt::StatsStrip, m_settings.on(Opt::StatsStrip) ? 0.0f : 1.0f); return true;
        case KeyAction::Interact:
            if (!fishingKey(true) && !interactWithNpc()) interact(true);
            return true;
        case KeyAction::PickUp: pickupTarget(); return true;
        case KeyAction::Stations: // the crafting menu: placeable stations
            m_game.showBuild = !m_game.showBuild;
            if (!m_game.showBuild) m_game.armedItem.clear();
            return true;
        case KeyAction::Inventory: return toggle(m_game.showInventory);
        case KeyAction::Crafting: return toggle(m_game.showCrafting);
        case KeyAction::Actions: return toggle(m_game.showActions);
        case KeyAction::Quests: return toggle(m_game.showQuests);
        default: break;
    }
    if (!m_online) return false;
    switch (a)
    {
        case KeyAction::NextTarget: cycleTarget(); return true;
        case KeyAction::Chat: openChat(""); return true;
        case KeyAction::ChatCommand: openChat("/"); return true;
        case KeyAction::Company: return toggle(m_game.showCompany); // Stage 12: the company window
        case KeyAction::Social:                                     // Stage 12: it asks who is online when it opens
            toggle(m_game.showSocial);
            if (m_game.showSocial && m_game.socialTab == "who") sendWhoQuery({}, false);
            return true;
        case KeyAction::WorldMap: toggleWorldMap(); return true;
        case KeyAction::Minimap:
            m_map.shown = !m_map.shown;
            saveUiLayout();
            return true;
        case KeyAction::Character:
        case KeyAction::Skills: // straight to the window's Skills tab (Stage 10)
        {
            const std::string tab = a == KeyAction::Skills ? "skills" : "character";
            m_game.showCharacter = !(m_game.showCharacter && m_uiCache.charTab == tab);
            m_uiCache.charTab = tab;
            if (m_game.showCharacter) setMouseLook(false);
            return true;
        }
        default: return false; // the held ones: readMoveKeys
    }
}

void ClientApp::onGameplayKeyUp(u16 key)
{
    const bool use = m_settings.keys().uses(KeyAction::Interact, key);
    if (use) fishingKey(false);
    if (m_game.holdingUse && (use || (m_game.heldBarKey != 0 && key == m_game.heldBarKey)))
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
    const bool alt = (SDL_GetModState() & SDL_KMOD_ALT) != 0;
    const i32 autoFlag = (m_settings.on(Opt::AutoLoot) && !alt) ? 1 : 0;
    if (m_game.hoverMob)
        if (const auto it = m_remotes.entities().find(m_game.hoverMob);
            it != m_remotes.entities().end() && (it->second.state & net::kStateDead) && (it->second.current.flags & net::kEntityLootable))
        {
            sendAction(net::ActionKind::LootCreature, {static_cast<i32>(m_game.hoverMob), autoFlag});
            return;
        }
    if (holdingRod()) // Stage 15: a rod casts at the water you look at
        if (const auto water = waterUnderAim(m_content.fishing.config().range))
        {
            sendAction(net::ActionKind::FishCast, {water->x, water->y, water->z});
            return;
        }
    const auto& t = m_game.target ? m_game.target : m_game.lastTarget;
    if (!t)
    {
        if (holdingRod()) toast("Look at water within reach to cast", true);
        else talkToNearest();
        return;
    }
    const BlockDef& def = m_content.blockRegistry.def(t->voxel.material());
    if (def.name == "mailbox") return openMailbox(t->cell); // Stage 12: the mail window
    if (def.name == "company_vault") // milestone 10: the company vault window
    {
        sendAction(net::ActionKind::CompanyVaultOpen, {t->cell.x, t->cell.y, t->cell.z});
        return;
    }
    if (def.loot) sendAction(net::ActionKind::UseBlock, {t->cell.x, t->cell.y, t->cell.z, autoFlag});
    else if (def.toggle || m_content.quests.blockMatters(def.name)) sendAction(net::ActionKind::UseBlock, {t->cell.x, t->cell.y, t->cell.z});
    else if (def.gather)
    {
        sendAction(net::ActionKind::GatherStart, {t->cell.x, t->cell.y, t->cell.z});
        m_game.holdingUse = hold;
    }
    else talkToNearest();
}

void ClientApp::pickupTarget()
{
    const auto& t = m_game.target ? m_game.target : m_game.lastTarget;
    if (t) sendAction(net::ActionKind::PickupProp, {t->cell.x, t->cell.y, t->cell.z});
}

void ClientApp::onGameplayMouse(int button)
{
    // WoW-style. Left click selects what's under the cursor (it never attacks), or places the
    // prop armed from the crafting menu against the targeted face (shift keeps it armed). Right
    // click on an enemy selects it and starts Auto Attack; on a dead lootable mob it loots;
    // on townsfolk it talks. Clicking a lootable chest loots it (Alt+click forces the loot dialog).
    const bool alt = (SDL_GetModState() & SDL_KMOD_ALT) != 0;
    const i32 autoFlag = (m_settings.on(Opt::AutoLoot) && !alt) ? 1 : 0;
    if (button == SDL_BUTTON_RIGHT)
    {
        if (m_game.softTarget)
        {
            const auto it = m_remotes.entities().find(m_game.softTarget);
            if (it != m_remotes.entities().end() && (it->second.state & net::kStateDead))
            {
                m_game.currentTarget = m_game.softTarget;
                if (it->second.current.flags & net::kEntityLootable)
                    sendAction(net::ActionKind::LootCreature, {static_cast<i32>(m_game.softTarget), autoFlag});
                return;
            }
            if (isHostile(m_game.softTarget)) startAutoAttack(m_game.softTarget);
            else if (!interactWithNpc()) m_game.currentTarget = m_game.softTarget;
            return;
        }
        if (m_game.target)
        {
            const BlockDef& def = m_content.blockRegistry.def(m_game.target->voxel.material());
            if (def.loot)
                sendAction(net::ActionKind::UseBlock, {m_game.target->cell.x, m_game.target->cell.y, m_game.target->cell.z, autoFlag});
        }
        return;
    }
    if (button != SDL_BUTTON_LEFT || !m_game.haveInventory) return;
    if (m_game.armedItem.empty())
    {
        if (m_game.softTarget)
        {
            m_game.currentTarget = m_game.softTarget;
            if (alt)
                if (const auto it = m_remotes.entities().find(m_game.softTarget);
                    it != m_remotes.entities().end() && (it->second.state & net::kStateDead) && (it->second.current.flags & net::kEntityLootable))
                    sendAction(net::ActionKind::LootCreature, {static_cast<i32>(m_game.softTarget), 0});
            return;
        }
        if (m_game.target)
        {
            const BlockDef& def = m_content.blockRegistry.def(m_game.target->voxel.material());
            if (def.loot)
                sendAction(net::ActionKind::UseBlock, {m_game.target->cell.x, m_game.target->cell.y, m_game.target->cell.z, autoFlag});
        }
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

std::vector<std::string> ClientApp::mountLines(const StackItemDef& d) const
{
    std::vector<std::string> out;
    const StatusDef* s = d.mount ? m_content.combat.status(d.mount->status) : nullptr;
    if (!s) return out;
    const auto it = s->percent.find("move_speed");
    const int pct = it == s->percent.end() ? 0 : static_cast<int>(std::lround(it->second * 100.0));
    out.push_back(std::format("  Mount: {} ({}% faster)", s->name, pct));
    if (d.mount->level > 1) out.push_back(std::format("  Requires level {}", d.mount->level));
    out.push_back(std::format("  {:.0f} s to summon, out of combat. Being hit, attacking, swimming or a dungeon gets you off", d.mount->castTime));
    out.push_back("  Double click to ride (again to get off), or put it on the action bar");
    return out;
}

std::vector<std::string> ClientApp::consumableLines(const StackItemDef& d, const std::string& variant) const
{
    std::vector<std::string> out;
    if (!d.consumable) return out;
    const ConsumableDef c = m_content.items.consumable(d, variant); // Stage 10: with an add-in variant's bonuses
    std::string restores;
    for (const auto& [amount, what] : {std::pair{c.heal, "health"}, std::pair{c.mana, "mana"}, std::pair{c.stamina, "stamina"}})
        if (amount > 0.0) restores += (restores.empty() ? "" : ", ") + std::format("{:.0f} {}", amount, what);
    if (!restores.empty()) out.push_back("  Restores " + restores);
    for (const auto& id : c.applyStatus)
    {
        const StatusDef* s = m_content.combat.status(id);
        std::string line = "  Grants " + (s ? s->name : id);
        if (s && s->duration > 0.0) line += std::format(" ({:.0f} s)", s->duration);
        if (s && !s->description.empty()) line += ": " + s->description;
        out.push_back(std::move(line));
    }
    for (const auto& id : c.clearStatus)
    {
        const StatusDef* s = id == "harmful" ? nullptr : m_content.combat.status(id);
        out.push_back("  Cures " + (id == "harmful" ? std::string("harmful effects") : s ? s->name :
                                                                                           id));
    }
    if (c.castTime > 0.0) out.push_back(std::format("  Takes {:.0f} s; moving or being hit stops it", c.castTime));
    if (c.when == ConsumableDef::When::OutOfCombat) out.push_back("  Not in combat");
    else if (c.when == ConsumableDef::When::Combat) out.push_back("  Only in combat");
    if (c.cooldown > 0.0)
        out.push_back(std::format("  Cooldown {:.0f} s", c.cooldown) + (c.cooldownGroup != d.id ? " (shared: " + c.cooldownGroup + ")" : std::string()));
    return out;
}

double ClientApp::itemCooldownLeft(const StackItemDef& d, double* total) const
{
    if (!d.consumable) return 0.0;
    const auto it = m_game.cooldowns.find(itemCooldownHash(d.consumable->cooldownGroup));
    if (it == m_game.cooldowns.end()) return 0.0;
    if (total) *total = it->second.total;
    return std::max(0.0, it->second.until - m_frameTime);
}

void ClientApp::useBarSlot(int slot, u16 key)
{
    if (!m_game.bar || slot < 0 || slot >= kActionBarSlots) return;
    const BarSlot& s = (*m_game.bar)[static_cast<size_t>(slot)];
    if (s.kind == BarKind::Item)
    {
        const StackItemDef* d = m_content.items.item(s.id);
        if (!d) return;
        if (d->mount) // Stage 15: a Bridle: ride, or get off
        {
            int at = -1;
            for (int i = 0; i < kInventorySlots && at < 0; ++i)
                if (const auto* st = std::get_if<ItemStack>(&m_game.inv.at(i)); st && st->item == s.id) at = i;
            if (at < 0) toast("You don't have " + d->name, true);
            else sendAction(net::ActionKind::UseItem, {at});
            return;
        }
        if (d->consumable) // Stage 9: use one (the smallest stack, so partial stacks go first; plain before add-in variants)
        {
            int best = -1;
            std::pair<bool, u32> bestRank{true, 0};
            for (int i = 0; i < kInventorySlots; ++i)
                if (const auto* st = std::get_if<ItemStack>(&m_game.inv.at(i)); st && st->item == s.id)
                {
                    const std::pair<bool, u32> rank{!st->variant.empty(), st->count};
                    if (best >= 0 && !(rank < bestRank)) continue;
                    best = i;
                    bestRank = rank;
                }
            if (best < 0) toast("No " + d->name + " left", true);
            else sendAction(net::ActionKind::UseItem, {best});
            return;
        }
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
    else if (s.id == "attack") toggleAutoAttack();
    else if (s.id == "pickup") pickupTarget();
    else if (s.id == "inventory") runKeyAction(KeyAction::Inventory, 0);
    else if (s.id == "crafting") runKeyAction(KeyAction::Crafting, 0);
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
    if (m_thirdPerson && !m_mouseLook && uiWantsMouse() && !m_game.holdingUse) return;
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
            static const char* kCats[] = {"Material", "Refined material", "Rune", "Placeable", "Item", "Consumable"};
            out.push_back(kCats[static_cast<int>(d->category)]);
            if (const MaterialDef* m = db.materialForItem(d->id)) out.push_back("  Crafting material: " + m->name + " (tier " + std::to_string(m->tier) + ")");
            if (const AffixDef* a = db.affix(d->affix))
            {
                out.push_back("  Applies \"" + a->name + "\" at a runeforge");
                statLines(out, a->flat, "    ");
                for (const auto& [k, v] : a->percent) out.push_back("    " + statLabel(k) + ": " + (v >= 0.0 ? "+" : "") + formatStat(v * 100.0) + "%");
                if (m_uiScripts && !a->script.empty())
                    for (auto& line : m_uiScripts->callHookStrings(a->script, "tooltip", {})) out.push_back("    " + line);
            }
            if (d->category == ItemCategory::Prop) out.push_back("  Put it on the action bar to place it");
            if (const RecipeDef* r = d->teaches.empty() ? nullptr : db.recipe(d->teaches)) // Stage 10: a recipe scroll
                out.push_back(m_game.recipes.contains(r->id) ? "  Teaches " + r->name + " (you know it)" : "  Teaches " + r->name + ": double click to learn it");
            if (d->consumable)
            {
                for (auto& line : consumableLines(*d, s->variant)) out.push_back(std::move(line));
                out.push_back("  Double click to use, or put it on the action bar");
            }
            if (d->mount) // Stage 15
                for (auto& line : mountLines(*d)) out.push_back(std::move(line));
        }
    }
    else if (const auto* g = std::get_if<GearInstance>(&c))
    {
        const GearDef* gd = db.gear(g->gear);
        out.push_back(gearName(*g, db));
        if (gd) out.push_back(std::string(equipSlotName(equipIndexFor(gd->slot))) + (gd->tool.empty() ? "" : " - gathering tool (" + gd->tool + ")"));
        if (m_content.config.durability.enabled) // Stage 9
            out.push_back(g->broken() ? std::string("Broken: no stats or affixes until a smith repairs it") :
                                        std::format("Durability {} / {}", g->durability, kMaxDurability));
        for (const auto& p : g->parts) out.push_back("  " + statLabel(p.slot) + ": " + db.displayName(p.part, p.material));
        out.push_back("Stats:");
        statLines(out, gearStats(*g, db));
        for (const auto& a : g->affixes)
        {
            const AffixDef* ad = db.affix(a);
            if (!ad) continue;
            out.push_back("Affix: " + ad->name);
            for (const auto& [k, v] : ad->percent) out.push_back("  " + statLabel(k) + ": " + (v >= 0.0 ? "+" : "") + formatStat(v * 100.0) + "%");
            if (m_uiScripts && !ad->script.empty())
                for (auto& line : m_uiScripts->callHookStrings(ad->script, "tooltip", {})) out.push_back("  " + line);
        }
        // Stage 14: its set, how many pieces of it you wear, and the bonuses (those you have marked).
        for (const auto& a : g->affixes)
            if (const SetDef* set = db.setOfAffix(a))
            {
                const auto worn = setPieces(m_game.inv, db);
                const int n = worn.contains(set->id) ? worn.at(set->id) : 0;
                out.push_back(std::format("{} set: you wear {}", set->name, n));
                for (const auto& b : set->bonuses)
                {
                    out.push_back(std::format("  {} pieces{}", b.pieces, n >= b.pieces ? " (active)" : ""));
                    statLines(out, b.flat, "    ");
                    for (const auto& [k, v] : b.percent) out.push_back("    " + statLabel(k) + ": " + (v >= 0.0 ? "+" : "") + formatStat(v * 100.0) + "%");
                    if (m_uiScripts && !b.script.empty())
                        for (auto& line : m_uiScripts->callHookStrings(b.script, "tooltip", {})) out.push_back("    " + line);
                }
            }
        if (m_uiScripts && gd && !gd->script.empty())
            for (auto& line : m_uiScripts->callHookStrings(gd->script, "tooltip", {{"upgrade", static_cast<double>(g->upgrade)}})) out.push_back(line);
    }
    return out;
}

// ---- slots ----------------------------------------------------------------------------------------

// ---- windows --------------------------------------------------------------------------------------

// What the cursor highlights: the nearer of the creature under it (seen, not behind a wall) and
// the targeted block, and the block only when there's something to do with it.
void ClientApp::updateHover()
{
    m_game.hoverMob = 0;
    m_game.hoverLoot.reset();
    m_game.hoverHarvest.reset();
    if (!m_online) return;
    const auto& t = m_game.target;
    if (m_game.softTarget)
        if (const auto it = m_remotes.entities().find(m_game.softTarget);
            it != m_remotes.entities().end() && it->second.kind == net::EntityKind::Creature &&
            (!(it->second.state & net::kStateDead) || (it->second.current.flags & net::kEntityLootable)))
        {
            // A creature wins unless a solid block is in the way: flowers and grass the ray
            // clips near the eye don't hide it.
            const BlockRegistry& blocks = m_content.blockRegistry;
            VoxelCollision collision(*m_world, &blocks);
            const glm::vec3 dir = aimDirection();
            glm::vec3 from = cameraPosition();
            float left = m_game.softTargetDistance;
            bool hidden = false;
            for (int i = 0; i < 16 && left > 0.0f; ++i)
            {
                const auto hit = collision.raycast(from, dir, left);
                if (!hit) break;
                if (blocks.def(hit->voxel.material()).solid)
                {
                    hidden = true;
                    break;
                }
                // Past the non-solid cell: leave it along the ray.
                const glm::vec3 lo = glm::vec3(hit->cell), rel = from + dir * hit->distance;
                float exit = 1e9f;
                for (int a = 0; a < 3; ++a)
                    if (std::abs(dir[a]) > 1e-6f) exit = std::min(exit, ((dir[a] > 0.0f ? lo[a] + 1.0f : lo[a]) - rel[a]) / dir[a]);
                const float step = hit->distance + std::max(exit, 0.0f) + 1e-3f;
                from += dir * step;
                left -= step;
            }
            if (!hidden)
            {
                m_game.hoverMob = m_game.softTarget;
                return;
            }
        }
    if (!t) return;
    const BlockDef& def = m_content.blockRegistry.def(t->voxel.material());
    if (def.loot || def.toggle || def.name == "mailbox" || def.name == "company_vault") m_game.hoverLoot = t->cell; // "E: open mailbox"
    else if (def.gather) m_game.hoverHarvest = t->cell;
}

void ClientApp::drawGameplayHud(const FrameView& view)
{
    const double now = m_frameTime;
    updateInteraction(now);
    updateSoftTarget();
    updateAutoAttack(now);
    updateHover();
    // Stations (client-side scan of streamed voxels; the server re-checks): the ones within reach
    // enable recipes, and every one within kStationLabelRange gets a debug label.
    if (m_online && now >= m_game.nextStationScan)
    {
        m_game.nextStationScan = now + 0.5;
        m_game.nearbyStations.clear();
        m_game.stationCells.clear();
        // Stations first, then the other labelled props.
        std::vector<std::string> names(std::begin(kActionStations), std::end(kActionStations));
        for (const auto& r : m_content.items.recipes())
            if (!r.station.empty() && std::find(names.begin(), names.end(), r.station) == names.end()) names.push_back(r.station);
        const size_t craftStations = names.size();
        for (const char* n : kLabelledProps)
            if (std::find(names.begin(), names.end(), n) == names.end()) names.emplace_back(n);
        const size_t kinds = names.size();
        std::vector<std::optional<MaterialId>> ids(kinds);
        for (size_t k = 0; k < kinds; ++k) ids[k] = m_content.blockRegistry.find(names[k]);
        std::vector<bool> near(kinds, false);
        const glm::vec3 c = m_player.position + glm::vec3(0.0f, 1.0f, 0.0f);
        const i32 cx = floorToInt(c.x), cy = floorToInt(c.y), cz = floorToInt(c.z);
        constexpr i32 r = kStationLabelRange;
        for (i32 y = cy - r; y <= cy + r; ++y)
            for (i32 z = cz - r; z <= cz + r; ++z)
                for (i32 x = cx - r; x <= cx + r; ++x)
                {
                    const auto m = m_world->voxelAt(x, y, z).material();
                    for (size_t k = 0; k < kinds; ++k)
                    {
                        if (!ids[k] || m != *ids[k]) continue;
                        const bool station = k < craftStations;
                        const bool inReach = station && std::abs(x - cx) <= kStationReach && std::abs(y - cy) <= kStationReach &&
                            std::abs(z - cz) <= kStationReach;
                        if (inReach) near[k] = true;
                        m_game.stationCells.push_back({{x, y, z}, station, inReach});
                    }
                }
        for (size_t k = 0; k < craftStations; ++k)
            if (near[k]) m_game.nearbyStations.push_back(names[k]);
    }
    if (!m_online) m_game.stationCells.clear();
    if (m_uiScripts) m_uiScripts->pollHotReload();

    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    // Debug labels over stations (Debug window, View): green when close enough to craft with.
    // World marks: hidden by what stands in front (docs/GAME_UI.md, "World marks").
    if (m_debugLabels)
    {
        ImDrawList* bg = m_marks.list();
        for (const auto& s : m_game.stationCells)
        {
            const glm::vec3 p = glm::vec3(s.cell) + glm::vec3(0.5f, 1.35f, 0.5f);
            // Pulled half a metre towards the camera, like the quest marks.
            const auto at = WorldMarks::project(view.viewProj, view.cameraPos, p, ds, 0.5f);
            if (!at) continue;
            const float sx = at->pos.x, sy = at->pos.y;
            if (sx < 0.0f || sy < 0.0f || sx > ds.x || sy > ds.y) continue;
            const BlockDef& def = m_content.blockRegistry.def(m_world->voxelAt(s.cell.x, s.cell.y, s.cell.z).material());
            std::string text = def.name + "  " + std::to_string(static_cast<int>(glm::length(p - view.cameraPos) + 0.5f)) + " m";
            if (!text.empty()) text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
            const ImVec2 ts = ImGui::CalcTextSize(text.c_str());
            const ImVec2 a{sx - ts.x * 0.5f - 4.0f, sy - ts.y - 2.0f};
            bg->AddRectFilled(a, {a.x + ts.x + 8.0f, a.y + ts.y + 4.0f}, IM_COL32(0, 0, 0, 150), 3.0f);
            bg->AddText({a.x + 4.0f, a.y + 2.0f}, s.inReach ? IM_COL32(140, 255, 150, 255) : s.station ? IM_COL32(255, 225, 140, 255) :
                                                                                                         IM_COL32(225, 230, 240, 255),
                text.c_str());
            m_marks.fill(at->depth);
        }
    }
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    // Toasts expire here; the game UI draws them.
    while (!m_game.toasts.empty() && m_game.toasts.front().until < now) m_game.toasts.pop_front();
    // Hover marker (the wire cube on harvestable blocks only; loot blocks and creatures glow in the
    // renderer instead), the ghost cell when a prop is armed, and the interaction hint.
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
        if (m_game.hoverHarvest) outline(*m_game.hoverHarvest, IM_COL32(255, 255, 255, 160));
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
        if (m_game.hoverLoot)
        {
            if (def.loot) hint = keyText("Click / {key:interact}: loot ") + def.name;
            else hint = def.toggle ? keyText("{key:interact}: ") + (def.toggle->hint.empty() ? "use " + def.name : def.toggle->hint) : keyText("{key:interact}: open ") + (def.name == "company_vault" ? std::string("the company vault") : def.name);
        }
        else if (m_game.hoverHarvest)
            hint = keyText("Hold {key:interact}: gather ") + def.name +
                (def.gather->tool.empty() ? std::string() : std::string(def.gather->toolRequired ? "  (needs " : "  (faster with ") + def.gather->tool + ")");
        if (placing) hint = "Left click: place " + sel->name + "   Right click / Esc: cancel";
        if (!hint.empty())
        {
            const ImVec2 ts = ImGui::CalcTextSize(hint.c_str());
            const glm::vec2 at = targetScreenPoint();
            dl->AddText({at.x - ts.x * 0.5f, at.y + 22.0f}, IM_COL32(255, 255, 255, 220), hint.c_str());
        }
    }
    if (m_game.hoverMob && m_game.armedItem.empty())
    {
        if (const auto it = m_remotes.entities().find(m_game.hoverMob);
            it != m_remotes.entities().end() && (it->second.state & net::kStateDead) && (it->second.current.flags & net::kEntityLootable))
        {
            const std::string hint = keyText("Right-click / {key:interact}: loot ") + it->second.name;
            const ImVec2 ts = ImGui::CalcTextSize(hint.c_str());
            const glm::vec2 at = targetScreenPoint();
            dl->AddText({at.x - ts.x * 0.5f, at.y + 22.0f}, IM_COL32(255, 225, 130, 230), hint.c_str());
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
    drawCombatHud(view);
    drawDungeonHud(view);
    drawSocialHud(view);
}

// ---- action bar (ADR-0015) ---------------------------------------------------------------------

} // namespace bq::client
