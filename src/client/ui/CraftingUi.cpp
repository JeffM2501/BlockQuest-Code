// The crafting window in the game UI (Stage 6B): refine, craft parts, assemble gear, upgrade and
// affix. Choices are selectable lists (no combo boxes); a details column shows costs and a
// preview. The server checks every request again.
#include "ClientApp.h"

#include "GameText.h"
#include "bq/items/Crafting.h"
#include "ui/UiHelpers.h"

#include <algorithm>
#include <format>

namespace bq::client
{

namespace
{
const char* const kTabs[][2] = {{"refine", "Refine"}, {"parts", "Parts"}, {"assemble", "Assemble"}, {"upgrade", "Upgrade"}, {"affix", "Affix"}};

std::unique_ptr<ui::Node> scrollList(float w, float h)
{
    auto l = uih::node(ui::NodeType::List);
    l->stack = ui::Stack::Column;
    l->spacing = 2;
    l->scroll = true;
    l->size = {w, h};
    l->padding = ui::Insets{2, 2, 6, 2};
    return l;
}
} // namespace

void ClientApp::bindCraftingUi()
{
    ui::Node* root = m_ui.screen("crafting");
    if (!root) return;
    if (ui::Node* b = root->find("craft.close")) b->onClick = [this]
    { m_game.showCrafting = false; };
    if (ui::Node* tabs = root->find("craft.tabs"))
    {
        tabs->clearChildren();
        for (const auto& t : kTabs)
        {
            auto b = uih::button(t[1], [this, id = std::string(t[0])]
            { m_uiCache.craftTab = id; }, "tab");
            b->id = std::string("tab.") + t[0];
            tabs->add(std::move(b));
        }
    }
    if (ui::Node* body = root->find("craft.body")) body->userText.clear(); // rebuild on the next update
}

void ClientApp::updateCraftingUi()
{
    m_ui.show("crafting", m_game.showCrafting && m_game.haveInventory);
    if (!m_game.showCrafting) return;
    ui::Node* root = m_ui.screen("crafting");
    ui::Node* body = root ? root->find("craft.body") : nullptr;
    if (!body) return;
    const ItemDatabase& db = m_content.items;
    const Inventory& inv = m_game.inv;
    const std::string& tab = m_uiCache.craftTab;

    if (ui::Node* tabs = root->find("craft.tabs"))
        for (auto& b : tabs->children) b->style = b->id == "tab." + tab ? "tab_active" : "tab";
    std::string stations;
    for (const auto& s : m_game.nearbyStations) stations += (stations.empty() ? "" : ", ") + s;
    if (ui::Node* l = root->find("craft.stations")) l->text = "Nearby stations: " + (stations.empty() ? std::string("none (hand crafting only)") : stations);

    // Rebuild only when something that's shown changed (inventory, selections, stations).
    std::string key = tab + "|" + stations + "|" + m_game.partId + "|" + m_game.materialId + "|" + m_game.gearId + "|" + std::to_string(m_game.selectedGear) + "|" +
        std::to_string(m_game.selectedRune) + "|";
    for (int s : m_game.assembleSlots) key += std::to_string(s) + ",";
    for (int r = 0; r < kInventorySlots; ++r)
        if (const auto* st = std::get_if<ItemStack>(&inv.at(r))) key += st->item + st->variant + std::to_string(st->count) + ";";
        else if (const auto* g = std::get_if<GearInstance>(&inv.at(r))) key += std::to_string(g->uid) + "+" + std::to_string(g->upgrade) + std::to_string(g->affixes.size()) + ";";
    for (int e = 0; e < kEquipSlots; ++e)
        if (const auto* g = inv.gearAt(kEquipBase + e)) key += "E" + std::to_string(g->uid) + "+" + std::to_string(g->upgrade) + std::to_string(g->affixes.size()) + ";";
    // Stage 10: skills, learned recipes and chosen add-ins change what the cards say.
    for (const auto& [id, xp] : m_game.skills.all()) key += "S" + id + std::to_string(xp);
    for (const auto& id : m_game.recipes) key += "R" + id;
    for (const auto& [rid, set] : m_game.addIns)
        for (const auto& item : set) key += "A" + rid + item;
    if (!uih::changed(*body, key)) return;

    // Skill lines (Stage 10; docs/SKILLS.md): the level a craft needs, and the XP it gives.
    const SkillDatabase& sdb = m_content.skills;
    auto skillLevel = [&](const std::string& skill)
    { return m_game.skills.level(sdb, skill); };
    auto needSkill = [&](ui::Node& col, const std::string& skill, int minLevel)
    {
        const SkillDef* s = sdb.find(skill);
        if (!s || minLevel <= 1) return true;
        const bool met = skillLevel(skill) >= minLevel;
        col.add(uih::label(std::format("Needs {} {}  (you: {})", s->name, minLevel, skillLevel(skill)), met ? "good" : "bad"));
        return met;
    };
    auto xpText = [&](const std::string& skill, u32 xp, int minLevel)
    {
        const SkillDef* s = sdb.find(skill);
        if (!s || xp == 0) return std::string();
        const u32 got = sdb.scaledXp(xp, skillLevel(skill), minLevel);
        return got ? std::format("+{} {} XP", got, s->name) : std::format("No {} XP (too easy now)", s->name);
    };

    auto needLine = [&](const std::string& item, u32 n)
    {
        const bool ok = inv.count(item) >= n;
        return std::make_pair(uih::label(std::format("{} x {}  (have {})", n, db.displayName(item), inv.count(item)), ok ? "good" : "bad"), ok);
    };
    auto stationNote = [&](ui::Node& col, const std::string& station)
    {
        if (!station.empty() && !stationNearby(station)) col.add(uih::label("Needs " + stationPhrase(station) + " nearby", "bad"));
    };
    auto choice = [&](const std::string& text, bool on, std::function<void()> f)
    {
        auto b = uih::button(text, std::move(f), on ? "choice_on" : "choice");
        b->textAlign = ui::Align::Start;
        b->fillW = true;
        return b;
    };
    auto gearChoices = [&]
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

    if (tab == "refine")
    {
        auto list = scrollList(640, 410);
        // Known recipes first; the ones still to learn after them, greyed (Stage 10).
        std::vector<const RecipeDef*> order;
        for (const auto& r : db.recipes())
            if (r.basic || m_game.recipes.contains(r.id)) order.push_back(&r);
        for (const auto& r : db.recipes())
            if (!r.basic && !m_game.recipes.contains(r.id)) order.push_back(&r);
        for (const RecipeDef* rp : order)
        {
            const RecipeDef& r = *rp;
            const bool known = r.basic || m_game.recipes.contains(r.id);
            auto card = uih::column(2);
            card->style = "panel";
            card->padding = ui::Insets{8, 6, 8, 6};
            card->fillW = true;
            auto head = uih::row(8);
            head->add(uih::label(r.name, "heading"));
            if (!r.station.empty()) head->add(uih::label("[" + r.station + "]", "small"));
            card->add(std::move(head));
            if (!known)
            {
                card->add(uih::label("Not known yet: learn it from a recipe scroll (trainers sell them)", "bad"));
                list->add(std::move(card));
                continue;
            }
            bool ok = stationNearby(r.station);
            ok &= needSkill(*card, r.skill, r.minLevel);
            for (const auto& in : r.inputs)
            {
                auto [l, have] = needLine(in.item, in.count);
                ok &= have;
                card->add(std::move(l));
            }
            // Add-ins (Stage 10; docs/ITEMS_AND_CRAFTING.md#add-ins): click to put one in or take it out.
            auto& chosen = m_game.addIns[r.id];
            std::erase_if(chosen, [&](const std::string& item)
            { return !r.addIn(item); });
            std::vector<std::string> variants;
            if (!r.addIns.empty())
            {
                card->add(uih::label(std::format("Add-ins: {} of {} chosen (optional)", chosen.size(), r.addInSlots), "small"));
                const StackItemDef* outDef = db.item(r.outputs.front().item);
                for (const auto& in : r.addIns)
                {
                    const bool on = chosen.contains(in.item);
                    const ItemVariant* v = outDef ? outDef->variant(in.variant) : nullptr;
                    const bool have = inv.count(in.item) >= in.count;
                    std::string text = std::format("{} {} x {}  (have {})", on ? "[x]" : "[ ]", in.count, db.displayName(in.item), inv.count(in.item));
                    if (v) text += " -> " + v->name;
                    const bool full = !on && static_cast<int>(chosen.size()) >= r.addInSlots;
                    auto b = choice(text, on, full ? std::function<void()>() : std::function<void()>([this, id = r.id, item = in.item]
                    {
                        auto& set = m_game.addIns[id];
                        if (!set.erase(item)) set.insert(item);
                    }));
                    b->enabled = !full;
                    card->add(std::move(b));
                    if (on)
                    {
                        ok &= have;
                        variants.push_back(in.variant);
                    }
                }
            }
            const std::string variant = ItemDatabase::joinVariant(variants);
            std::string outs;
            for (size_t i = 0; i < r.outputs.size(); ++i)
                outs += (outs.empty() ? "" : ", ") + std::to_string(r.outputs[i].count) + " x " + db.displayName(r.outputs[i].item, i == 0 ? variant : std::string());
            auto foot = uih::row(10);
            std::vector<std::string> strs{r.id};
            strs.insert(strs.end(), chosen.begin(), chosen.end());
            auto craft = uih::button("Craft", [this, strs, skill = r.skill]
            {
                if (const u32 req = sendAction(net::ActionKind::Refine, {}, strs))
                    m_game.pendingCraftAnim[req] = std::string(model::craftClipForSkill(skill));
            });
            craft->enabled = ok;
            foot->add(std::move(craft));
            foot->add(uih::label("-> " + outs, "small"));
            if (const std::string x = xpText(r.skill, r.xp, r.minLevel); !x.empty()) foot->add(uih::label(x, "small"));
            card->add(std::move(foot));
            stationNote(*card, r.station);
            list->add(std::move(card));
        }
        body->add(std::move(list));
    }
    else if (tab == "parts")
    {
        if (m_game.partId.empty() && !db.parts().empty()) m_game.partId = db.parts().front().id;
        const PartDef* part = db.part(m_game.partId);
        auto parts = scrollList(190, 410);
        for (const auto& p : db.parts()) parts->add(choice(p.name, p.id == m_game.partId, [this, id = p.id]
        { m_game.partId = id; }));
        body->add(std::move(parts));
        auto mats = scrollList(190, 410);
        const MaterialDef* mat = db.material(m_game.materialId);
        if (part)
            for (const auto& m : db.materials())
                if (part->accepts(m.category))
                {
                    const SkillDef* s = sdb.partSkill(nameOf(m.category));
                    const int need = sdb.tierLevel(m.tier);
                    // The skill level it needs, in place of the tier where there is one (the details say whether it's met).
                    const std::string req = s && need > 1 ? std::format("{} {}", s->name, need) : std::format("tier {}", m.tier);
                    mats->add(choice(std::format("{}  ({})", m.name, req), mat && m.id == mat->id, [this, id = m.id]
                    { m_game.materialId = id; }));
                }
        body->add(std::move(mats));
        auto detail = uih::column(4);
        detail->size.x = 230;
        if (part && mat && part->accepts(mat->category))
        {
            const auto lines = describeSlot(ItemStack{part->id, mat->id, 1});
            for (size_t i = 0; i < lines.size(); ++i) detail->add(uih::wrapped(lines[i], 230, i == 0 ? "heading" : "small"));
            detail->add(uih::label("Costs:", "heading"));
            auto [l, have] = needLine(mat->item, static_cast<u32>(part->cost));
            detail->add(std::move(l));
            bool skilled = true;
            if (const SkillDef* s = sdb.partSkill(nameOf(mat->category)))
            {
                const int need = sdb.tierLevel(mat->tier);
                skilled = needSkill(*detail, s->id, need);
                if (const std::string x = xpText(s->id, sdb.partXpPerTier() * static_cast<u32>(std::max(1, mat->tier)), need); !x.empty()) detail->add(uih::label(x, "small"));
            }
            const SkillDef* partSkill = sdb.partSkill(nameOf(mat->category));
            auto craft = uih::button("Craft part", [this, p = part->id, m = mat->id, skill = partSkill ? partSkill->id : std::string("carpentry")]
            {
                if (const u32 req = sendAction(net::ActionKind::CraftPart, {}, {p, m}))
                    m_game.pendingCraftAnim[req] = std::string(model::craftClipForSkill(skill));
            });
            craft->enabled = have && skilled && stationNearby("workbench");
            detail->add(std::move(craft));
            stationNote(*detail, "workbench");
        }
        else detail->add(uih::wrapped("Choose a part, then a material it can be made of.", 230, "small"));
        body->add(std::move(detail));
    }
    else if (tab == "assemble")
    {
        if (m_game.gearId.empty() && !db.gearTemplates().empty()) m_game.gearId = db.gearTemplates().front().id;
        auto gears = scrollList(200, 410);
        for (const auto& g : db.gearTemplates())
            gears->add(choice(std::format("{}  ({})", g.name, equipSlotName(equipIndexFor(g.slot))), g.id == m_game.gearId, [this, id = g.id]
            {
                    m_game.gearId = id;
                    m_game.assembleSlots.clear(); }));
        body->add(std::move(gears));
        const GearDef* gd = db.gear(m_game.gearId);
        auto detail = uih::column(5);
        detail->size.x = 430;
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
                detail->add(uih::label(statLabel(ps.name) + (ps.optional ? "  (optional)" : ""), "heading"));
                // The bag's parts that fit this slot, as slots to click.
                auto row = uih::row(4);
                int candidates = 0;
                for (int b = 0; b < kInventorySlots; ++b)
                    if (const auto* st = std::get_if<ItemStack>(&inv.at(b)); st && std::find(ps.accepts.begin(), ps.accepts.end(), st->item) != ps.accepts.end())
                    {
                        auto s = uih::node(ui::NodeType::Slot, "slot");
                        s->size = {40, 40};
                        fillSlot(*s, inv.at(b));
                        s->checked = sel == b;
                        s->onClick = [this, i, b]
                        {
                            if (i < m_game.assembleSlots.size()) m_game.assembleSlots[i] = m_game.assembleSlots[i] == b ? -1 : b;
                        };
                        row->add(std::move(s));
                        ++candidates;
                    }
                if (!candidates) row->add(uih::label("No fitting parts in your bag", "bad"));
                detail->add(std::move(row));
                if (cur) preview.parts.push_back({ps.name, cur->item, cur->variant});
                else if (!ps.optional) ok = false;
            }
            detail->add(uih::label("Preview", "heading"));
            std::vector<std::string> stats;
            for (const auto& [k, v] : gearStats(preview, db))
                if (std::abs(v) > 1e-6) stats.push_back(statLabel(k) + ": " + (v > 0 ? "+" : "") + formatStat(v));
            if (stats.empty()) detail->add(uih::label("(pick the parts)", "small"));
            for (const auto& l : stats) detail->add(uih::label(l, "small"));
            auto go = uih::button("Assemble", [this, id = gd->id]
            {
                if (const u32 req = sendAction(net::ActionKind::Assemble, m_game.assembleSlots, {id}))
                    m_game.pendingCraftAnim[req] = std::string(model::craftClipForSkill("carpentry"));
            });
            go->enabled = ok;
            detail->add(std::move(go));
            stationNote(*detail, "workbench");
        }
        body->add(std::move(detail));
    }
    else if (tab == "upgrade" || tab == "affix")
    {
        const auto refs = gearChoices();
        auto list = scrollList(300, 410);
        if (refs.empty()) list->add(uih::label("No gear yet.", "small"));
        for (int ref : refs) list->add(choice(gearName(ref), m_game.selectedGear == ref, [this, ref]
        { m_game.selectedGear = ref; }));
        body->add(std::move(list));
        auto detail = uih::column(5);
        detail->size.x = 320;
        const GearInstance* g = inv.gearAt(m_game.selectedGear);
        if (tab == "upgrade")
        {
            if (!g) detail->add(uih::label("Choose a piece of gear.", "small"));
            else
            {
                const MaterialDef* m = g->parts.empty() ? nullptr : db.material(g->parts.front().material);
                if (g->upgrade >= kMaxUpgrade) detail->add(uih::label(std::format("Fully upgraded (+{}).", kMaxUpgrade), "small"));
                else if (m && !m->item.empty())
                {
                    detail->add(uih::wrapped(std::format("+{} -> +{}  (stats x{:.2f} -> x{:.2f})", g->upgrade, g->upgrade + 1, 1.0 + 0.08 * g->upgrade, 1.0 + 0.08 * (g->upgrade + 1)), 320, "heading"));
                    detail->add(uih::label("Costs:", "small"));
                    auto [l, have] = needLine(m->item, upgradeCost(*g));
                    detail->add(std::move(l));
                    const auto& award = sdb.upgradeAward();
                    const int need = sdb.upgradeLevel(g->upgrade + 1);
                    const bool skilled = needSkill(*detail, award.skill, need);
                    if (const std::string x = xpText(award.skill, award.xp, need); !x.empty()) detail->add(uih::label(x, "small"));
                    auto up = uih::button("Upgrade", [this, ref = m_game.selectedGear]
                    {
                        if (const u32 req = sendAction(net::ActionKind::Upgrade, {ref}))
                            m_game.pendingCraftAnim[req] = std::string(model::craftClipForSkill("smithing"));
                    });
                    up->enabled = have && skilled && stationNearby("forge");
                    detail->add(std::move(up));
                    stationNote(*detail, "forge");
                }
            }
        }
        else
        {
            detail->add(uih::label(std::format("Runes (gear takes up to {} affixes)", kMaxAffixes), "heading"));
            bool any = false;
            for (int b = 0; b < kInventorySlots; ++b)
            {
                const auto* st = std::get_if<ItemStack>(&inv.at(b));
                const StackItemDef* d = st ? db.item(st->item) : nullptr;
                if (!d || d->category != ItemCategory::Rune) continue;
                any = true;
                detail->add(choice(std::format("{}  x{}", d->name, st->count), m_game.selectedRune == b, [this, b]
                { m_game.selectedRune = b; }));
            }
            if (!any) detail->add(uih::wrapped("No runes (craft them at a runeforge, or find them in chests).", 320, "small"));
            auto apply = uih::button("Apply rune", [this]
            {
                if (const u32 req = sendAction(net::ActionKind::Affix, {m_game.selectedGear, m_game.selectedRune}))
                    m_game.pendingCraftAnim[req] = std::string(model::craftClipForSkill("enchanting"));
            });
            apply->enabled = g && Inventory::isBag(m_game.selectedRune) && stationNearby("runeforge");
            detail->add(std::move(apply));
            stationNote(*detail, "runeforge");
        }
        body->add(std::move(detail));
    }
}

} // namespace bq::client
