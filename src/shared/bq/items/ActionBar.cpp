#include "bq/items/ActionBar.h"

#include "bq/combat/CombatData.h"
#include "bq/items/Inventory.h"
#include "bq/items/ItemData.h"

#include <nlohmann/json.hpp>

#include <algorithm>

namespace bq
{

namespace
{

constexpr ActionDef kActions[] = {
    {"attack", "Auto Attack", "Keep attacking your target with your weapon's basic attack until you press it again, change target or it dies. Right click an enemy to start.", 0xB03A2EFF, "broadsword"},
    {"interact", "Interact", "Gather the targeted node or open the targeted chest (same as E).", 0x4F9A5AFF, "hand"},
    {"pickup", "Pick Up", "Pick up the targeted prop you placed (same as X).", 0xB07A3CFF, "grappling-hook"},
    {"inventory", "Inventory", "Open or close the inventory (same as I).", 0x7A6A55FF, "ammo-bag"},
    {"crafting", "Crafting", "Open or close crafting (same as C).", 0x8A5A2EFF, "anvil"},
    {"fly", "Fly", "Toggle flying, where the server allows it (same as F).", 0x4F7FC0FF, "feathered-wing"},
    {"camera", "Camera", "Switch first / third person (same as V).", 0x6B6B80FF, "telescope"},
};

} // namespace

const char* nameOf(BarKind k)
{
    switch (k)
    {
        case BarKind::Action: return "action";
        case BarKind::Item: return "item";
        case BarKind::Ability: return "ability";
        case BarKind::Empty: break;
    }
    return "";
}

std::optional<BarKind> barKindFromString(std::string_view s)
{
    if (s.empty()) return BarKind::Empty;
    if (s == "action") return BarKind::Action;
    if (s == "item") return BarKind::Item;
    if (s == "ability") return BarKind::Ability;
    return std::nullopt;
}

std::span<const ActionDef> actionDefs() { return kActions; }

const ActionDef* findAction(std::string_view id)
{
    for (const auto& a : kActions)
        if (id == a.id) return &a;
    return nullptr;
}

std::string validateBarSlot(const BarSlot& s, const ItemDatabase& db, const CombatDatabase* combat)
{
    switch (s.kind)
    {
        case BarKind::Empty:
            return s.id.empty() ? std::string() : "an empty slot has no id";
        case BarKind::Action:
            return findAction(s.id) ? std::string() : "unknown action '" + s.id + "'";
        case BarKind::Item:
        {
            const StackItemDef* d = db.item(s.id);
            if (!d) return "unknown item '" + s.id + "'";
            if (d->category == ItemCategory::Prop) return d->name + " is placed from the crafting menu on the right, not the action bar";
            if (d->category != ItemCategory::Consumable && d->category != ItemCategory::Mount)
                return d->name + " can't go on the action bar (only consumables and mounts)";
            return {};
        }
        case BarKind::Ability:
            if (!combat) return "abilities need combat data";
            return combat->ability(s.id) ? std::string() : "unknown ability '" + s.id + "'";
    }
    return "bad slot kind";
}

int addAbilitiesToBar(ActionBar& bar, const std::vector<const AbilityDef*>& abilities)
{
    int added = 0;
    for (const AbilityDef* a : abilities)
    {
        const BarSlot s{BarKind::Ability, a->id};
        if (std::find(bar.begin(), bar.end(), s) != bar.end()) continue;
        auto free = std::find_if(bar.begin(), bar.end(), [](const BarSlot& b)
        {
            return b.kind == BarKind::Empty;
        });
        if (free == bar.end()) break;
        *free = s;
        ++added;
    }
    return added;
}

ActionBar defaultActionBar(const Inventory& inv, const ItemDatabase& db, const std::vector<const AbilityDef*>& abilities)
{
    (void)inv; // placeables live in the crafting menu, not on the bar
    (void)db;
    ActionBar bar;
    size_t n = 0;
    bar[n++] = {BarKind::Action, "attack"};
    for (const AbilityDef* a : abilities)
        if (n < bar.size()) bar[n++] = {BarKind::Ability, a->id};
    if (n < bar.size()) bar[n++] = {BarKind::Action, "interact"};
    return bar;
}

bool ensureAutoAttack(ActionBar& bar)
{
    const BarSlot attack{BarKind::Action, "attack"};
    if (std::find(bar.begin(), bar.end(), attack) != bar.end()) return false;
    auto free = bar[0].kind == BarKind::Empty ? bar.begin() : std::find_if(bar.begin(), bar.end(), [](const BarSlot& b)
    { return b.kind == BarKind::Empty; });
    if (free == bar.end()) return false;
    *free = attack;
    return true;
}

std::string actionBarToJson(const ActionBar& bar)
{
    nlohmann::json slots = nlohmann::json::array();
    for (const auto& s : bar)
    {
        if (s.kind == BarKind::Empty) slots.push_back(nullptr);
        else slots.push_back({{nameOf(s.kind), s.id}});
    }
    return nlohmann::json{{"version", 1}, {"slots", slots}}.dump(2);
}

std::optional<ActionBar> actionBarFromJson(std::string_view text, const ItemDatabase& db, const CombatDatabase* combat)
{
    const auto j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object() || !j.contains("slots") || !j["slots"].is_array()) return std::nullopt;
    ActionBar bar;
    const auto& slots = j["slots"];
    for (size_t i = 0; i < slots.size() && i < bar.size(); ++i)
    {
        const auto& e = slots[i];
        if (!e.is_object() || e.size() != 1) continue;
        const auto it = e.begin();
        const auto kind = barKindFromString(it.key());
        if (!kind || *kind == BarKind::Empty || !it.value().is_string()) continue;
        BarSlot s{*kind, it.value().get<std::string>()};
        if (validateBarSlot(s, db, combat).empty()) bar[i] = std::move(s);
    }
    return bar;
}

} // namespace bq
