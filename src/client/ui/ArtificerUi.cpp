// The Artificer's commission window (Stage 11; docs/ITEMS_AND_CRAFTING.md#rolled-gear): what to
// make (weapon, offhand, an armour slot, ring or amulet) and one or two stat focuses; Commission
// hands over a voucher and the server rolls the piece into the bag. Stage 14: a set, for its seal in
// place of the voucher, from the set's level; only the set's slots can be made. Opened from the
// Artificer's dialog; closed with Esc or the close button.
#include "ClientApp.h"

#include "bq/items/GearRoller.h"
#include "ui/UiHelpers.h"

#include <algorithm>
#include <format>

namespace bq::client
{

namespace
{

const char* slotLabel(EquipSlot s)
{
    switch (s)
    {
        case EquipSlot::Weapon: return "Weapon";
        case EquipSlot::Offhand: return "Shield";
        case EquipSlot::Helm: return "Helm";
        case EquipSlot::Chest: return "Chest";
        case EquipSlot::Legs: return "Legs";
        case EquipSlot::Boots: return "Boots";
        case EquipSlot::Ring: return "Ring";
        case EquipSlot::Amulet: return "Amulet";
        default: return "?";
    }
}

// The best materials the roller uses at a tier cap ("Iron, Pine, Amethyst, Wolf Leather").
std::string bestMaterials(const ItemDatabase& db, int cap)
{
    int top = 0;
    for (const auto& m : db.materials())
        if (m.category != MaterialCategory::Relic && m.tier <= cap) top = std::max(top, m.tier);
    std::string out;
    for (const auto& m : db.materials())
        if (m.category != MaterialCategory::Relic && m.tier == top) out += (out.empty() ? "" : ", ") + m.name;
    return out;
}

} // namespace

void ClientApp::bindArtificerUi()
{
    ui::Node* r = m_ui.screen("artificer");
    if (!r) return;
    if (ui::Node* b = r->find("art.close")) b->onClick = [this]
    { m_game.commission.reset(); };
    if (ui::Node* b = r->find("art.make")) b->onClick = [this]
    {
        const auto& c = m_game.commission;
        if (!c || c->slot < 0 || c->focus.empty()) return;
        sendAction(net::ActionKind::Commission,
            {static_cast<i32>(c->artificer), static_cast<i32>(kRollSlots[static_cast<size_t>(c->slot)]), c->focus[0], c->focus.size() > 1 ? c->focus[1] : -1, c->set});
    };
    for (const char* id : {"art.slots", "art.focus", "art.sets"})
        if (ui::Node* n = r->find(id)) n->userText.clear();
}

void ClientApp::updateArtificerUi()
{
    auto& g = m_game;
    m_ui.show("artificer", g.commission.has_value());
    ui::Node* r = m_ui.screen("artificer");
    if (!r || !g.commission) return;
    auto& c = *g.commission;
    const ItemDatabase& db = m_content.items;
    const int level = g.character ? g.character->level : 1;
    // Stage 14: a set takes its seal in place of the voucher, and only makes its own slots.
    if (c.set >= static_cast<int>(db.sets().size())) c.set = -1;
    const SetDef* set = c.set >= 0 ? &db.sets()[static_cast<size_t>(c.set)] : nullptr;
    const AffixDef* setAffix = set ? db.affix(set->affix) : nullptr;
    auto slotFits = [&](int i)
    { return !setAffix || std::find(setAffix->slots.begin(), setAffix->slots.end(), kRollSlots[static_cast<size_t>(i)]) != setAffix->slots.end(); };
    if (c.slot >= 0 && !slotFits(c.slot)) c.slot = -1;
    const std::string& token = set ? set->seal : m_content.config.artificer.voucher;
    const std::string tokenName = set ? db.displayName(set->seal) : std::string("voucher");
    const u32 vouchers = g.inv.count(token);
    if (ui::Node* n = r->find("art.title")) n->text = c.name + ": commission gear";
    if (ui::Node* n = r->find("art.vouchers"))
        n->text = set ? std::format("{} x {}", vouchers, tokenName) : std::format("{} voucher{}", vouchers, vouchers == 1 ? "" : "s");
    if (ui::Node* n = r->find("art.note"))
        n->text = std::format("At level {}: materials up to tier {} ({}), {} affix{}.", level, rollTierCap(level), bestMaterials(m_content.items, rollTierCap(level)),
            level >= 10 ? 2 : 1, level >= 10 ? "es" : "");
    if (ui::Node* b = r->find("art.make"))
    {
        b->enabled = vouchers > 0 && c.slot >= 0 && !c.focus.empty();
        b->text = set ? "Commission (1 seal)" : "Commission (1 voucher)";
        b->tooltip = vouchers == 0 ? (set ? "You have no " + tokenName + " (level " + std::to_string(set->level) + " creatures drop them)" :
                                            std::string("You have no voucher (bounty contracts pay them)")) :
            c.slot < 0             ? "Pick what to make" :
            c.focus.empty()        ? "Pick a focus" :
            set                    ? "Hand over the seal; the piece goes to your bag" :
                                     "Hand over a voucher; the piece goes to your bag";
    }
    std::string key = std::to_string(c.slot) + "/" + std::to_string(c.set) + "/" + std::to_string(level);
    for (int f : c.focus) key += "," + std::to_string(f);
    for (const auto& s : db.sets()) key += ";" + std::to_string(g.inv.count(s.seal));
    if (ui::Node* list = r->find("art.slots"); list && uih::changed(*list, key))
        for (size_t i = 0; i < kRollSlots.size(); ++i)
        {
            auto b = uih::button(slotLabel(kRollSlots[i]), [this, i]
            {
                if (m_game.commission) m_game.commission->slot = static_cast<int>(i);
            }, c.slot == static_cast<int>(i) ? "tab_active" : "tab");
            if (!slotFits(static_cast<int>(i)))
            {
                b->enabled = false;
                b->tooltip = "The " + set->name + " set has no piece for this";
            }
            list->add(std::move(b));
        }
    if (ui::Node* list = r->find("art.sets"); list && uih::changed(*list, key))
    {
        auto none = uih::button("None", [this]
        {
            if (m_game.commission) m_game.commission->set = -1;
        }, c.set < 0 ? "tab_active" : "tab");
        none->tooltip = "An ordinary piece, for a voucher";
        list->add(std::move(none));
        for (size_t i = 0; i < db.sets().size(); ++i)
        {
            const SetDef& s = db.sets()[i];
            const u32 seals = g.inv.count(s.seal);
            auto b = uih::button(std::format("{} ({})", s.name, seals), [this, i]
            {
                if (m_game.commission) m_game.commission->set = static_cast<int>(i);
            }, c.set == static_cast<int>(i) ? "tab_active" : "tab");
            b->enabled = level >= s.level;
            b->tooltip = level < s.level ? std::format("Needs level {}", s.level) :
                seals == 0               ? "You have no " + db.displayName(s.seal) + std::format(" (level {} creatures drop them)", s.level) :
                                           "Make a piece of this set for its seal";
            list->add(std::move(b));
        }
    }
    if (ui::Node* list = r->find("art.focus"); list && uih::changed(*list, key))
        for (size_t i = 0; i < kGearFocusCount; ++i)
        {
            const auto f = static_cast<GearFocus>(i);
            const bool on = std::find(c.focus.begin(), c.focus.end(), static_cast<int>(i)) != c.focus.end();
            auto row = uih::row(8);
            auto b = uih::button(labelOf(f), [this, i]
            {
                if (!m_game.commission) return;
                auto& fs = m_game.commission->focus;
                const int v = static_cast<int>(i);
                if (const auto it = std::find(fs.begin(), fs.end(), v); it != fs.end()) fs.erase(it);
                else
                {
                    if (fs.size() >= 2) fs.erase(fs.begin()); // a third pick replaces the oldest
                    fs.push_back(v);
                }
            }, on ? "tab_active" : "tab");
            b->size.x = 110;
            row->add(std::move(b));
            row->add(uih::label(statsOf(f), "small"));
            list->add(std::move(row));
        }
}

} // namespace bq::client
