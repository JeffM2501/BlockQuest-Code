// The HUD in the game UI (Stage 6B): player frame, statuses, cast and gather bars, target frame,
// toasts, gold, the action bar and the menu buttons, the death screen, and floating combat text.
#include "ClientApp.h"

#include "GameText.h"
#include "bq/items/Crafting.h"
#include "ui/UiHelpers.h"

#include <glm/vec4.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace bq::client
{

namespace
{

// Slot ids name what a drag carries: "bag.12", "equip.103", "bar.3", "act.interact", "abil.cleave".
std::pair<std::string, std::string> payloadOf(const ui::Node& n)
{
    const auto dot = n.id.find('.');
    if (dot == std::string::npos) return {};
    return {n.id.substr(0, dot), n.id.substr(dot + 1)};
}

std::optional<glm::vec2> projectTo(const FrameView& view, const glm::vec3& p, glm::vec2 logical)
{
    const glm::vec4 clip = view.viewProj * glm::vec4(p, 1.0f);
    if (clip.w <= 0.1f) return std::nullopt;
    return glm::vec2{(clip.x / clip.w * 0.5f + 0.5f) * logical.x, (1.0f - (clip.y / clip.w * 0.5f + 0.5f)) * logical.y};
}

ui::Color opaque(u32 rgba, float shade = 1.0f)
{
    auto c = [&](int shift)
    { return static_cast<u32>(std::clamp(static_cast<float>((rgba >> shift) & 0xFF) * shade, 0.0f, 255.0f)); };
    return (c(24) << 24) | (c(16) << 16) | (c(8) << 8) | 0xFFu;
}

} // namespace

void ClientApp::bindHud()
{
    if (ui::Node* root = m_ui.screen("hud"))
    {
        auto toggle = [this](bool& flag)
        { return [this, &flag]
          { flag = !flag; if (flag) setMouseLook(false); }; };
        if (ui::Node* b = root->find("menu.inventory")) b->onClick = toggle(m_game.showInventory);
        if (ui::Node* b = root->find("menu.crafting")) b->onClick = toggle(m_game.showCrafting);
        if (ui::Node* b = root->find("menu.character")) b->onClick = toggle(m_game.showCharacter);
        if (ui::Node* b = root->find("menu.actions")) b->onClick = toggle(m_game.showActions);
        if (ui::Node* b = root->find("build.toggle")) b->onClick = [this]
        {
            m_game.showBuild = !m_game.showBuild;
            if (!m_game.showBuild) m_game.armedItem.clear();
        };
        if (ui::Node* bar = root->find("actionbar"))
        {
            bar->userText.clear();
            bar->clearChildren();
            for (int i = 0; i < kActionBarSlots; ++i)
            {
                auto s = uih::node(ui::NodeType::Slot, "slot");
                s->id = "bar." + std::to_string(i);
                s->size = {44, 44};
                s->user = i;
                s->onClick = [this, i]
                { useBarSlot(i, 0); };
                s->onRightClick = [this, i]
                {
                    if (m_game.bar && (*m_game.bar)[static_cast<size_t>(i)].kind != BarKind::Empty) setBarSlot(i, BarKind::Empty, {});
                };
                // Drops: another bar button (swap), an action / ability (Actions window), a placeable.
                s->onDrop = [this, i](ui::Node& from)
                {
                    const auto [kind, what] = payloadOf(from);
                    if (kind == "bar")
                    {
                        const int f = std::stoi(what);
                        if (f != i) sendAction(net::ActionKind::SwapBarSlots, {f, i});
                    }
                    else if (kind == "act") setBarSlot(i, BarKind::Action, what);
                    else if (kind == "abil") setBarSlot(i, BarKind::Ability, what);
                    else if (kind == "bag")
                    {
                        const auto* st = std::get_if<ItemStack>(&m_game.inv.at(std::stoi(what)));
                        const StackItemDef* d = st ? m_content.items.item(st->item) : nullptr;
                        if (d && (d->consumable || d->mount)) setBarSlot(i, BarKind::Item, d->id);
                        else if (d && d->category == ItemCategory::Prop) toast(keyText("Place stations from the crafting menu on the right ({key:stations})"), true);
                        else toast("Only consumables and mounts go on the action bar", true);
                    }
                };
                bar->add(std::move(s));
            }
        }
    }
    if (ui::Node* root = m_ui.screen("respawn"))
        if (ui::Node* b = root->find("respawn.now")) b->onClick = [this]
        { sendAction(net::ActionKind::Respawn); };
    if (ui::Node* root = m_ui.screen("hud"))
        if (ui::Node* t = root->find("target")) t->onRightClick = [this] { // Stage 15: target markers (docs/SOCIAL.md#target-markers); the server says who may
            const net::NetId id = m_game.currentTarget;
            const auto it = m_remotes.entities().find(id);
            if (!id || it == m_remotes.entities().end() || it->second.kind != net::EntityKind::Creature || !m_game.party) return;
            MenuItems items;
            for (u8 i = 1; i <= net::kTargetMarkerCount; ++i)
            {
                std::string label = net::nameOf(static_cast<net::TargetMarker>(i));
                label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
                items.push_back({"Mark: " + label, [this, id, i]
                { sendAction(net::ActionKind::SetMarker, {static_cast<i32>(id), static_cast<i32>(i)}); }});
            }
            items.push_back({"Clear marker", [this, id]
            { sendAction(net::ActionKind::SetMarker, {static_cast<i32>(id), 0}); }});
            openMenu(it->second.name, std::move(items));
        };
    if (ui::Node* root = m_ui.screen("loot"))
    {
        if (ui::Node* b = root->find("loot.close")) b->onClick = [this]
        {
            m_game.loot.reset();
            sendAction(net::ActionKind::LootClose);
        };
        if (ui::Node* b = root->find("loot.all")) b->onClick = [this]
        { sendAction(net::ActionKind::LootAll); };
        if (ui::Node* c = root->find("loot.auto")) c->onClick = [this, c]
        {
            setOption(Opt::AutoLoot, c->checked ? 1.0f : 0.0f);
        };
    }
}

void ClientApp::updateHud(const FrameView& view, double t)
{
    ui::Node* root = m_ui.screen("hud");
    if (!root) return;
    const CombatDatabase& cdb = m_content.combat;
    const auto& s = m_game.self;
    const double now = m_frameTime > 0.0 ? m_frameTime : t;
    auto set = [&](const char* id, auto fn)
    {
        if (ui::Node* n = root->find(id)) fn(*n);
    };
    auto frac = [](u32 a, u32 b)
    { return b ? static_cast<float>(a) / static_cast<float>(b) : 0.0f; };

    // ---- player frame ----
    set("player", [&](ui::Node& n)
    {
        n.visible = m_game.haveSelf;
    });
    set("player.health", [&](ui::Node& n)
    {
        n.value = frac(s.health, s.maxHealth);
        n.text = std::format("{} / {}", s.health, s.maxHealth);
    });
    set("player.stamina", [&](ui::Node& n)
    {
        n.value = frac(s.stamina, s.maxStamina);
        // Exhausted (docs/CLIMBING.md): the bar pulses red until it has recovered.
        const bool tired = s.state & net::kStateExhausted;
        const bool pulse = calm() || std::fmod(now, 0.6) < 0.3;
        n.color = tired ? (pulse ? 0xE05A4AFFu : 0x9A3A30FFu) : 0xC9A227FFu; // hud.json's stamina colour
        n.tooltip = tired ? "Stamina (exhausted: no sprinting or climbing until it recovers)" : "Stamina";
    });
    set("player.mana", [&](ui::Node& n)
    {
        n.value = frac(s.mana, s.maxMana);
    });
    set("player.breath", [&](ui::Node& n)
    {
        // Only while some air is used up (under water, or refilling after).
        n.visible = m_game.haveSelf && s.breath < 255;
        n.value = static_cast<float>(s.breath) / 255.0f;
        n.tooltip = std::format("Breath ({:.0f} s)", static_cast<float>(s.breath) / 255.0f * static_cast<float>(s.maxBreath));
    });
    if (m_game.character)
    {
        const auto& c = *m_game.character;
        const ClassDef* cls = cdb.classByHash(c.spec ? c.spec : c.cls);
        set("player.level", [&](ui::Node& n)
        {
            n.text = std::format("Lv {}  {}", c.level, cls ? cls->name : std::string("(no class)"));
        });
        set("player.xp", [&](ui::Node& n)
        {
            n.value = c.xpToNext ? static_cast<float>(c.xp) / static_cast<float>(c.xpToNext) : 1.0f;
            n.tooltip = c.xpToNext ? std::format("Experience {} / {}", c.xp, c.xpToNext) : "Experience (level cap)";
        });
        set("gold.text", [&](ui::Node& n)
        {
            n.text = std::to_string(c.gold);
        });
    }

    // ---- statuses (own and target) ----
    const net::NetId me = m_net.welcome() ? m_net.welcome()->entityId : 0;
    auto fillStatuses = [&](ui::Node& row, net::NetId who, float size)
    {
        std::string key;
        std::vector<std::tuple<const StatusDef*, float, u8>> list;
        if (const auto it = m_game.statuses.find(who); it != m_game.statuses.end())
            for (const auto& st : it->second.update.statuses)
                if (const StatusDef* d = cdb.statusByHash(st.status))
                {
                    const float left = st.remaining - static_cast<float>(now - it->second.at);
                    if (left <= 0.0f) continue;
                    list.emplace_back(d, left, st.stacks);
                    key += d->id + std::to_string(st.stacks) + ",";
                }
        if (uih::changed(row, key))
            for (const auto& [d, left, stacks] : list)
            {
                auto icon = uih::node(ui::NodeType::Slot, "status");
                icon->size = {size, size};
                icon->color = opaque(d->color, 0.85f);
                icon->text = d->name.substr(0, 1);
                icon->corner = stacks > 1 ? std::to_string(stacks) : "";
                icon->tooltip = d->name + (d->description.empty() ? "" : "\n" + d->description);
                icon->tooltipLines = [name = d->name, desc = d->description, harmful = d->harmful]
                {
                    std::vector<std::string> l{name};
                    if (!desc.empty()) l.push_back(desc);
                    l.push_back(harmful ? "Harmful" : "Helpful");
                    return l;
                };
                row.add(std::move(icon));
            }
        // Seconds left as the badge (kept current without rebuilding).
        size_t i = 0;
        for (auto& c : row.children)
            if (i < list.size()) c->badge = std::format("{:.0f}", std::ceil(std::get<1>(list[i++])));
    };
    set("statuses", [&](ui::Node& n)
    {
        fillStatuses(n, me, 30.0f);
    });

    // ---- cast and gather bars ----
    set("cast", [&](ui::Node& n)
    {
        n.visible = false;
        if (!m_game.cast) return;
        const auto& c = *m_game.cast;
        const AbilityDef* a = cdb.abilityByHash(c.ability);
        const float k = static_cast<float>((now - c.start) / std::max(0.01, c.end - c.start));
        if (k > 1.05f) return;
        n.visible = true;
        n.value = c.channel ? 1.0f - k : k;
        n.color = a ? opaque(a->color) : 0xD4AF37FF;
        n.text = std::format("{}  {:.1f}", a ? a->name : std::string("?"), std::max(0.0, c.end - now));
    });
    set("gather", [&](ui::Node& n)
    {
        const net::FishingState& fish = m_game.fishing; // Stage 15: the fishing line shares the bar
        if (fish.phase != net::FishPhase::None && !m_game.gather)
        {
            n.visible = true;
            n.color = 0x6FA8DCFF;
            if (fish.phase == net::FishPhase::Waiting)
            {
                n.value = 0.0f;
                n.text = keyText("Fishing... ({key:interact} when it bites)");
            }
            else if (fish.phase == net::FishPhase::Bite)
            {
                n.value = 1.0f;
                n.color = 0xF0C040FF;
                n.text = keyText("A bite! Press {key:interact}");
            }
            else
            {
                n.value = std::clamp(fish.progress, 0.0f, 1.0f);
                const float t = std::clamp(fish.tension, 0.0f, 1.0f); // green to red as the line strains
                const u32 r = static_cast<u32>(80 + 175 * t), g = static_cast<u32>(200 - 150 * t);
                n.color = (r << 24) | (g << 16) | (60u << 8) | 0xFFu;
                n.text = std::format("{}  line {:.0f}%  {:.0f}s", keyText(fish.pulling ? "Reeling (hold {key:interact})" : "Easing off (hold {key:interact} to reel)"), t * 100.0f, fish.timeLeft);
            }
            return;
        }
        n.visible = m_game.gather.has_value();
        if (!n.visible) return;
        n.color = 0x6CC36CFF; // the layout's (fishing recolours it)
        const double dur = std::max(0.01, static_cast<double>(m_game.gather->seconds));
        n.value = static_cast<float>(std::clamp((now - m_game.gatherStart) / dur, 0.0, 1.0));
        n.text = "Gathering";
    });

    // ---- target frame: the selected target, else what's under the cursor ----
    const net::NetId tid = m_game.currentTarget ? m_game.currentTarget : m_game.softTarget;
    const auto tit = m_remotes.entities().find(tid);
    set("target", [&](ui::Node& n)
    {
        n.visible = tit != m_remotes.entities().end();
    });
    if (tit != m_remotes.entities().end())
    {
        const auto& e = tit->second;
        const bool creature = e.kind == net::EntityKind::Creature;
        const CreatureDef* cd = creature ? cdb.creatureByHash(e.archetype) : nullptr;
        set("target.name", [&](ui::Node& n)
        {
            const bool dead = (e.state & net::kStateDead) != 0;
            const bool lootable = dead && (e.current.flags & net::kEntityLootable);
            n.text = std::format("{}  ({}){}{}", e.name, e.level, lootable ? "  - dead (loot)" : dead ? "  - dead" :
                                                                                                        "",
                m_game.currentTarget ? "" : "   (hover)");
            // Green: leaves you alone (npcs, factions neutral to players; Stage 11); orange: fights you.
            // A guard fights you once you're at a tier with no service with its faction (Hostile).
            bool peaceful = cd && (cd->npc || (!cd->faction.empty() && !m_content.factions.hostileToPlayers(m_content.factions.index(cd->faction))));
            if (cd && cd->guard)
                if (const FactionDef* gf = m_content.factions.find(cd->faction); gf && gf->reputation)
                {
                    auto it = m_game.reputation.find(gf->id);
                    peaceful = m_content.factions.tierAt(it == m_game.reputation.end() ? 0 : it->second).service;
                }
            n.color = peaceful ? teamColour(false, 0x9BD38AFF) : creature ? teamColour(true, 0xFFBE96FF) :
                                                                            0xDCF0FFFF;
        });
        set("target.health", [&](ui::Node& n)
        {
            n.value = static_cast<float>(e.health) / 255.0f;
            n.color = creature ? teamColour(true, 0xC8403AFF) : teamColour(false, 0x46BE50FF);
            n.text = std::to_string(static_cast<int>(std::lround(e.health / 2.55))) + "%";
        });
        set("target.cast", [&](ui::Node& n)
        {
            const auto cit = m_game.remoteCasts.find(tid);
            n.visible = cit != m_game.remoteCasts.end() && now < cit->second.end;
            if (!n.visible) return;
            const AbilityDef* a = cdb.abilityByHash(cit->second.ability);
            n.value = static_cast<float>((now - cit->second.start) / std::max(0.01, cit->second.end - cit->second.start));
            n.text = a ? a->name : "casting";
        });
        set("target.statuses", [&](ui::Node& n)
        {
            fillStatuses(n, tid, 20.0f);
        });
        set("target.dps", [&](ui::Node& n)
        {
            const auto dit = m_game.dps.find(tid);
            n.visible = dit != m_game.dps.end() && now - dit->second.last < 8.0;
            if (!n.visible) return;
            const double span = std::max(1.0, dit->second.last - dit->second.start);
            n.text = std::format("your DPS {:.1f}  ({:.0f} in {:.0f} s)", dit->second.total / span, dit->second.total, span);
        });
    }

    // ---- toasts ----
    std::erase_if(m_game.toasts, [&](const auto& tt)
    {
        return tt.until < now;
    });
    set("toasts", [&](ui::Node& n)
    {
            std::string key;
            for (const auto& tt : m_game.toasts) key += tt.text + (tt.error ? "!" : "") + "\n";
            if (uih::changed(n, key))
                for (const auto& tt : m_game.toasts)
                {
                    // The panel has the frame and the padding; the label only the style's text
                    // colour (with the style itself it would draw a second, tight frame).
                    const char* style = tt.error ? "toast_error" : "toast";
                    auto p = uih::node(ui::NodeType::Panel, style);
                    p->add(uih::label(tt.text, {}, m_ui.style(style).text));
                    p->passThrough = true;
                    n.add(std::move(p));
                } });

    // ---- action bar ----
    if (ui::Node* bar = root->find("actionbar"); bar && m_game.bar)
        for (int i = 0; i < kActionBarSlots && i < static_cast<int>(bar->children.size()); ++i)
        {
            ui::Node& sn = *bar->children[static_cast<size_t>(i)];
            const BarSlot& slot = (*m_game.bar)[static_cast<size_t>(i)];
            u32 color = 0;
            std::string name, desc, icon, image;
            bool usable = true;
            std::string corner;
            float cd = 0.0f;
            if (slot.kind == BarKind::Action)
            {
                if (const ActionDef* a = findAction(slot.id))
                {
                    color = a->color;
                    name = a->name;
                    desc = a->description;
                    icon = a->icon;
                }
                const auto& tg = m_game.target ? m_game.target : m_game.lastTarget;
                if (slot.id == "interact")
                {
                    const BlockDef* def = tg ? &m_content.blockRegistry.def(tg->voxel.material()) : nullptr;
                    usable = def && (def->gather || def->loot);
                }
                else if (slot.id == "pickup") usable = tg.has_value();
                else if (slot.id == "attack") usable = isHostile(m_game.currentTarget) || isHostile(m_game.softTarget);
                else if (slot.id == "fly") usable = m_net.welcome() && m_net.welcome()->allowFly;
            }
            else if (slot.kind == BarKind::Item)
            {
                if (const StackItemDef* d = m_content.items.item(slot.id))
                {
                    color = d->color;
                    name = d->name;
                    icon = d->icon;
                    image = itemIcon(d->id);
                    desc = "Click to arm it, then left click the ground to place it (shift: keep placing).";
                    if (d->mount) // Stage 15: a Bridle
                    {
                        desc.clear();
                        for (const auto& line : mountLines(*d)) desc += (desc.empty() ? "" : "\n") + line.substr(2);
                    }
                    if (d->consumable) // Stage 9: what it does, and its cooldown sweep
                    {
                        desc.clear();
                        for (const auto& line : consumableLines(*d)) desc += (desc.empty() ? "" : "\n") + line.substr(2);
                        double total = 0.0;
                        const double left = itemCooldownLeft(*d, &total);
                        if (left > 0.0 && total > 0.0) cd = static_cast<float>(std::clamp(left / total, 0.0, 1.0));
                    }
                }
                const u32 count = m_game.haveInventory ? m_game.inv.count(slot.id) : 0;
                corner = std::to_string(count);
                usable = count > 0;
            }
            else if (slot.kind == BarKind::Ability)
            {
                if (const AbilityDef* a = cdb.ability(slot.id))
                {
                    color = a->color;
                    name = a->name;
                    icon = a->icon;
                    desc = a->description;
                    if (a->cost > 0.0) desc += std::format("\nCosts {:.0f} {}", a->cost, a->resource == ResourceKind::Mana ? "mana" : "stamina");
                    if (a->cooldown > 0.0) desc += std::format("   Cooldown {:.0f} s", a->cooldown);
                    const u32 h = ItemDatabase::hashId(a->id);
                    const bool known = m_game.character && std::find(m_game.character->abilities.begin(), m_game.character->abilities.end(), h) != m_game.character->abilities.end();
                    const double have = a->resource == ResourceKind::Mana ? m_game.self.mana : a->resource == ResourceKind::Stamina ? m_game.self.stamina :
                                                                                                                                      1e9;
                    usable = known && have + 1e-6 >= a->cost && hasWeaponFor(m_game.inv, m_content.items, a->weapon);
                    const double left = abilityCooldownLeft(*a);
                    double total = 0.0;
                    if (auto cdi = m_game.cooldowns.find(h); cdi != m_game.cooldowns.end() && cdi->second.until > m_frameTime) total = cdi->second.total;
                    if (total <= 0.0 || (a->globalCooldown && m_game.gcdUntil - m_frameTime >= left - 1e-6)) total = cdb.progression().globalCooldown;
                    if (left > 0.0 && total > 0.0) cd = static_cast<float>(std::clamp(left / total, 0.0, 1.0));
                    if (left >= 1.0) corner = std::to_string(static_cast<int>(std::ceil(left)));
                    if (!known) desc += "\n(You don't know this ability.)";
                }
            }
            sn.icon = icon;
            sn.image = image;
            // Icons fade when unusable; swatches (no icon) darken as before.
            sn.color = !color ? 0 : !icon.empty() ? ((opaque(color) & 0xFFFFFF00u) | (usable ? 0xFFu : 0x55u)) :
                                                    opaque(color, usable ? 1.0f : 0.4f);
            sn.text.clear();
            for (size_t k = 0; k < name.size() && sn.text.size() < 2; ++k)
                if (k == 0 || name[k - 1] == ' ') sn.text += name[k];
            sn.badge = m_barKeys[static_cast<size_t>(i)];
            sn.corner = corner;
            sn.cooldown = cd;
            sn.checked = (slot.kind == BarKind::Item && m_game.armedItem == slot.id) ||
                (slot.kind == BarKind::Action && slot.id == "attack" && m_game.autoAttack && (calm() || std::fmod(now, 0.8) < 0.55)); // pulses while on
            sn.tooltipLines = name.empty() ? std::function<std::vector<std::string>()>{} : [name, desc]
            {
                std::vector<std::string> l{name};
                size_t a = 0;
                while (a <= desc.size() && !desc.empty())
                {
                    const size_t b = desc.find('\n', a);
                    l.push_back(desc.substr(a, b == std::string::npos ? std::string::npos : b - a));
                    if (b == std::string::npos) break;
                    a = b + 1;
                }
                l.push_back("Click or press the key. Drag to move, right click to clear.");
                return l;
            };
        }

    // ---- crafting menu (right): the placeable stations you carry, and Pick Up ----
    if (ui::Node* list = root->find("build.list"))
    {
        list->visible = m_game.showBuild && m_game.haveInventory;
        if (ui::Node* tb = root->find("build.toggle")) tb->checked = m_game.showBuild;
        if (list->visible)
        {
            std::vector<std::pair<const StackItemDef*, u32>> props;
            for (int i = 0; i < kInventorySlots; ++i)
                if (const auto* st = std::get_if<ItemStack>(&m_game.inv.at(i)))
                    if (const StackItemDef* d = m_content.items.item(st->item); d && d->category == ItemCategory::Prop)
                    {
                        auto it = std::find_if(props.begin(), props.end(), [&](const auto& pr)
                        { return pr.first == d; });
                        if (it == props.end()) props.emplace_back(d, st->count);
                        else it->second += st->count;
                    }
            std::string key = m_game.armedItem + "|";
            for (const auto& [d, n] : props) key += d->id + ":" + std::to_string(n) + ",";
            if (uih::changed(*list, key))
            {
                for (const auto& [d, n] : props)
                {
                    auto ps = uih::node(ui::NodeType::Slot, "slot");
                    ps->size = {44, 44};
                    ps->icon = d->icon;
                    ps->image = itemIcon(d->id);
                    ps->color = opaque(d->color);
                    ps->corner = std::to_string(n);
                    ps->checked = m_game.armedItem == d->id;
                    const std::string id = d->id, name = d->name;
                    ps->tooltipLines = [name]
                    { return std::vector<std::string>{name, "Click, then left click the ground to place it (shift: keep placing).", "Right click or Esc cancels."}; };
                    ps->onClick = [this, id]
                    { m_game.armedItem = m_game.armedItem == id ? std::string() : id; };
                    list->add(std::move(ps));
                }
                if (props.empty()) list->add(uih::label("No stations: craft a workbench, forge or campfire", "small"));
                auto pick = uih::node(ui::NodeType::Slot, "slot");
                pick->size = {44, 44};
                pick->icon = "grappling-hook";
                pick->color = 0xB07A3CFF;
                pick->tooltipLines = [this]
                { return std::vector<std::string>{"Pick Up", keyText("Pick up the targeted station you placed ({key:pick_up}).")}; };
                pick->onClick = [this]
                { pickupTarget(); };
                list->add(std::move(pick));
            }
        }
    }

    // ---- death ----
    m_ui.show("respawn", m_game.haveSelf && (s.state & net::kStateDead));

    // ---- loot dialog ----
    m_ui.show("loot", m_game.loot.has_value());
    if (m_game.loot)
        if (ui::Node* lr = m_ui.screen("loot"))
        {
            const net::LootState& loot = *m_game.loot;
            if (ui::Node* title = lr->find("loot.title")) title->text = loot.title.empty() ? "Loot" : loot.title;
            if (ui::Node* cb = lr->find("loot.auto")) cb->checked = m_settings.on(Opt::AutoLoot);
            if (ui::Node* allBtn = lr->find("loot.all")) allBtn->enabled = loot.gold > 0 || !loot.items.empty();
            if (ui::Node* list = lr->find("loot.items"))
            {
                std::string key = std::format("{}|{}|{},{},{}|{}", static_cast<int>(loot.source), loot.entity, loot.x, loot.y, loot.z, loot.gold);
                for (const auto& it : loot.items)
                {
                    u32 cnt = 1;
                    if (const auto* st = std::get_if<ItemStack>(&it.content)) cnt = st->count;
                    key += std::format(";{}:{}", it.id, cnt);
                }
                if (uih::changed(*list, key))
                {
                    if (loot.gold > 0)
                    {
                        auto row = uih::row(8);
                        row->fillW = true;
                        auto takeGold = [this]
                        { sendAction(net::ActionKind::LootTake, {0}); };
                        auto icon = uih::node(ui::NodeType::Icon);
                        icon->icon = "coins";
                        icon->color = 0xE6C775FF;
                        icon->size = {28, 28};
                        row->add(std::move(icon));
                        row->add(uih::label(std::format("{} gold", loot.gold), "bold", 0xF0D888FF));
                        row->onClick = takeGold;
                        list->add(std::move(row));
                    }
                    for (const auto& it : loot.items)
                    {
                        auto row = uih::row(8);
                        row->fillW = true;
                        auto takeItem = [this, id = it.id]
                        { sendAction(net::ActionKind::LootTake, {static_cast<i32>(id)}); };
                        auto slot = uih::node(ui::NodeType::Slot, "slot");
                        slot->size = {36, 36};
                        fillSlot(*slot, it.content);
                        slot->onClick = takeItem;
                        row->add(std::move(slot));
                        const auto desc = describeSlot(it.content);
                        row->add(uih::label(desc.empty() ? "Item" : desc.front(), "small"));
                        row->onClick = takeItem;
                        list->add(std::move(row));
                    }
                }
            }
        }

    // ---- group loot box (Stage 15; docs/SOCIAL.md#the-group-loot-box) ----
    m_ui.show("grouploot", !m_game.groupLoot.empty());
    if (!m_game.groupLoot.empty())
        if (ui::Node* gr = m_ui.screen("grouploot"))
            if (ui::Node* list = gr->find("grouploot.boxes"))
            {
                const double since = now - m_game.groupLootAt;
                std::string key;
                for (const auto& b : m_game.groupLoot)
                {
                    key += std::format("{}|{}|", b.id, static_cast<int>(std::max(0.0, b.timeLeft - since)));
                    for (const auto& it : b.items) key += std::format("{}:{}:{};", it.id, static_cast<int>(it.mine), it.votes);
                }
                if (uih::changed(*list, key))
                    for (const auto& b : m_game.groupLoot)
                    {
                        const int left = static_cast<int>(std::ceil(std::max(0.0, b.timeLeft - since)));
                        list->add(uih::label(std::format("{}   ({} s)", b.title, left), "bold", 0xF0D888FF));
                        for (const auto& it : b.items)
                        {
                            auto row = uih::row(6);
                            row->fillW = true;
                            auto slot = uih::node(ui::NodeType::Slot, "slot");
                            slot->size = {36, 36};
                            fillSlot(*slot, it.content);
                            row->add(std::move(slot));
                            auto col = uih::column(2);
                            const auto desc = describeSlot(it.content);
                            col->add(uih::label(desc.empty() ? "Item" : desc.front(), "small"));
                            col->add(uih::label(std::format("{} of {} voted", it.votes, b.voters), "small", 0xA0A0A0FF));
                            row->add(std::move(col));
                            auto spacer = uih::node(ui::NodeType::Spacer);
                            spacer->fillW = true;
                            row->add(std::move(spacer));
                            for (const auto& [vote, text] : {std::pair{net::LootVote::Need, "Need"}, std::pair{net::LootVote::Greed, "Greed"}, std::pair{net::LootVote::Pass, "Pass"}})
                            {
                                auto btn = uih::button(it.mine == vote ? std::format("[{}]", text) : std::string(text), [this, box = b.id, item = it.id, vote]
                                { sendAction(net::ActionKind::LootVote, {static_cast<i32>(box), static_cast<i32>(item), static_cast<i32>(vote)}); }, "tab");
                                btn->checked = it.mine == vote;
                                row->add(std::move(btn));
                            }
                            list->add(std::move(row));
                        }
                    }
            }

    // ---- floating combat text (drawn under the windows, over the world) ----
    m_ui.worldLayer = [this, view, now, me](ui::DrawList& out)
    {
        const glm::vec2 logical = m_ui.logicalSize();
        // Stage 15: target markers over the creatures they're on (stand-in glyphs until the art
        // agent's marker icons; docs/SOCIAL.md#target-markers).
        for (const auto& mk : m_game.markers)
        {
            const auto it = m_remotes.entities().find(mk.entity);
            if (it == m_remotes.entities().end()) continue;
            static constexpr std::pair<const char*, u32> kGlyph[] = {{"", 0}, {"skull", 0xF2F2F2FF}, {"x-mark", 0xE84A3CFF}, {"sun-symbol", 0xF5D33DFF},
                {"moon-sun", 0x9FD3F5FF}, {"cubes", 0x4A8CF0FF}, {"diamond", 0xC77DF0FF}};
            const auto& [glyph, color] = kGlyph[std::min<size_t>(static_cast<size_t>(mk.marker), net::kTargetMarkerCount)];
            const u32 cp = m_ui.iconCodepoint(glyph);
            if (!cp) continue;
            if (auto p = projectTo(view, it->second.current.position + glm::vec3(0.0f, 2.9f, 0.0f), logical))
            {
                std::string s;
                ui::appendUtf8(s, cp);
                const glm::vec2 sz = m_ui.measure("icons", s);
                m_ui.drawText(out, "icons", glm::vec2(p->x, p->y) - sz * 0.5f + glm::vec2(1.5f), s, 0x000000C0u);
                m_ui.drawText(out, "icons", glm::vec2(p->x, p->y) - sz * 0.5f, s, color);
            }
        }
        for (const auto& f : m_game.floats)
        {
            glm::vec3 at = f.at;
            if (f.on == me) at = eyePosition() + glm::vec3(0.0f, 0.6f, 0.0f);
            else if (const auto it = m_remotes.entities().find(f.on); it != m_remotes.entities().end()) at = it->second.current.position + glm::vec3(0.0f, 2.2f, 0.0f);
            const float age = static_cast<float>(now - f.born);
            if (age < 0.0f || age > 1.2f) continue;
            if (auto p = projectTo(view, at + glm::vec3(f.drift, age * 0.9f, 0.0f), logical))
            {
                const float fade = std::clamp(1.0f - (age - 0.7f) / 0.5f, 0.0f, 1.0f);
                const u32 a = static_cast<u32>(255.0f * fade);
                m_ui.drawText(out, "float", {p->x + 1.5f, p->y - 10.0f + 1.5f}, f.text, a & 0xFFu, ui::Align::Center);
                m_ui.drawText(out, "float", {p->x, p->y - 10.0f}, f.text, (opaque(f.color) & 0xFFFFFF00u) | (a & 0xFFu), ui::Align::Center);
            }
        }
    };
}

} // namespace bq::client
