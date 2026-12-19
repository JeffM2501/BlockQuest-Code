// The crafting window in the game UI (Stage 6B): refine, craft parts, assemble gear, upgrade and
// affix. Choices are selectable lists (no combo boxes); a details column shows costs and a
// preview. The server checks every request again.
#include "ClientApp.h"

#include "GameText.h"
#include "bq/items/Crafting.h"
#include "ui/UiHelpers.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <format>
#include <map>

namespace bq::client
{

namespace
{
const char* const kTabs[][2] = {{"refine", "Refine"}, {"parts", "Parts"}, {"assemble", "Assemble"}, {"upgrade", "Upgrade"}, {"affix", "Affix"}};

std::unique_ptr<ui::Node> scrollList(float w, float h, float spacing = 2.0f)
{
    auto l = uih::node(ui::NodeType::List);
    l->stack = ui::Stack::Column;
    l->spacing = spacing;
    l->scroll = true;
    l->size = {w, h};
    l->padding = ui::Insets{2, 2, 6, 2};
    return l;
}

int parsedQty(const ui::Node* n)
{
    if (!n) return 1;
    const std::string& t = n->edit.text();
    if (t.empty()) return 1;
    int v = 0;
    const auto [ptr, ec] = std::from_chars(t.data(), t.data() + t.size(), v);
    (void)ptr;
    if (ec != std::errc{} || v <= 0) return 1;
    return std::clamp(v, 1, 999);
}

std::string lowerAscii(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (char c : s) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

std::vector<std::string> splitSearchTokens(std::string_view q)
{
    std::vector<std::string> out;
    size_t i = 0;
    while (i < q.size())
    {
        while (i < q.size() && std::isspace(static_cast<unsigned char>(q[i]))) ++i;
        const size_t start = i;
        while (i < q.size() && !std::isspace(static_cast<unsigned char>(q[i]))) ++i;
        if (i > start) out.push_back(lowerAscii(q.substr(start, i - start)));
    }
    return out;
}

bool matchesTokens(std::string_view haystack, const std::vector<std::string>& tokens)
{
    if (tokens.empty()) return true;
    const std::string low = lowerAscii(haystack);
    for (const auto& t : tokens)
        if (low.find(t) == std::string::npos) return false;
    return true;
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
    if (ui::Node* b = root->find("craft.search.clear")) b->onClick = [this]
    {
        if (ui::Node* r = m_ui.screen("crafting"))
            if (ui::Node* s = r->find("craft.search")) s->edit.setText("");
    };
    if (ui::Node* q = root->find("craft.qty"))
    {
        if (q->edit.text().empty()) q->edit.setText("1");
        q->onChange = [q](const std::string& s)
        {
            std::string digits;
            for (char c : s)
                if (c >= '0' && c <= '9') digits.push_back(c);
            if (digits != s) q->edit.setText(digits);
        };
    }
    auto setQty = [this](int v)
    {
        if (ui::Node* r = m_ui.screen("crafting"))
            if (ui::Node* q = r->find("craft.qty")) q->edit.setText(std::to_string(std::clamp(v, 1, 999)));
    };
    if (ui::Node* b = root->find("craft.qty.dec")) b->onClick = [this, setQty]
    {
        if (ui::Node* r = m_ui.screen("crafting")) setQty(parsedQty(r->find("craft.qty")) - 1);
    };
    if (ui::Node* b = root->find("craft.qty.inc")) b->onClick = [this, setQty]
    {
        if (ui::Node* r = m_ui.screen("crafting")) setQty(parsedQty(r->find("craft.qty")) + 1);
    };
    if (ui::Node* b = root->find("craft.qty.max")) b->onClick = [this, setQty]
    {
        setQty(std::max(1, m_uiCache.craftMaxAvailable));
    };
    if (ui::Node* cb = root->find("craft.have_mats"))
    {
        cb->checked = m_uiCache.craftHaveMats;
        cb->onClick = [this, cb]
        { m_uiCache.craftHaveMats = cb->checked; };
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

    const ui::Node* searchNode = root->find("craft.search");
    const std::string searchQuery = searchNode ? searchNode->edit.text() : std::string();
    const auto searchTokens = splitSearchTokens(searchQuery);
    if (ui::Node* clr = root->find("craft.search.clear")) clr->enabled = !searchQuery.empty();
    if (ui::Node* cb = root->find("craft.have_mats")) cb->checked = m_uiCache.craftHaveMats;
    const bool haveMatsOnly = m_uiCache.craftHaveMats;
    const bool supportsQty = (tab == "refine" || tab == "parts" || tab == "assemble");
    if (ui::Node* qr = root->find("craft.qty.row")) qr->visible = supportsQty;
    const int qty = supportsQty ? parsedQty(root->find("craft.qty")) : 1;
    if (ui::Node* dec = root->find("craft.qty.dec")) dec->enabled = qty > 1;
    if (ui::Node* inc = root->find("craft.qty.inc")) inc->enabled = qty < 999;

    // Keep each list's scroll offset across selections, crafts and tab switches so picking or
    // crafting an item never scrolls away from it.
    for (const auto& ch : body->children)
        if (!ch->id.empty()) m_uiCache.craftScroll[ch->id] = ch->scrollY;

    // Rebuild only when something that's shown changed (inventory, selections, stations, search, qty).
    std::string key = tab + "|" + stations + "|" + searchQuery + (haveMatsOnly ? "|M1" : "|M0") + "|Q" + std::to_string(qty) + "|" + m_game.partId + "|" + m_game.materialId + "|" + m_game.gearId + "|" + std::to_string(m_game.selectedGear) + "|" +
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
    if (ui::Node* maxBtn = root->find("craft.qty.max")) maxBtn->enabled = m_uiCache.craftMaxAvailable > 1 && qty != m_uiCache.craftMaxAvailable;
    if (!uih::changed(*body, key)) return;

    auto makeList = [&](const char* id, float w, float h, float spacing = 2.0f)
    {
        auto l = scrollList(w, h, spacing);
        l->id = id;
        if (auto it = m_uiCache.craftScroll.find(id); it != m_uiCache.craftScroll.end()) l->scrollY = it->second;
        return l;
    };
    auto setQtyText = [this](int v)
    {
        if (ui::Node* r = m_ui.screen("crafting"))
            if (ui::Node* q = r->find("craft.qty")) q->edit.setText(std::to_string(std::clamp(v, 1, 999)));
    };
    m_uiCache.craftMaxAvailable = 1;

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
    auto stationRequirement = [&](const std::string& station) -> std::string
    {
        if (station.empty() || stationNearby(station)) return {};
        bool craftable = false;
        for (const auto& rec : db.recipes())
            for (const auto& out : rec.outputs)
                if (const StackItemDef* it = db.item(out.item); it && it->placeBlock == station) craftable = true;
        if (craftable) return "Stand near " + stationPhrase(station) + " (craft one in Refine & place it, or use one in town)";
        return "Stand near " + stationPhrase(station);
    };
    auto explainBlockers = [&](ui::Node& col, ui::Node& btn, const std::string& action, const std::vector<std::string>& reasons, float width)
    {
        btn.enabled = reasons.empty();
        if (reasons.empty()) return;
        std::vector<std::string> tip{"To " + action + ":"};
        for (const auto& r : reasons) tip.push_back("- " + r);
        btn.tooltipLines = [tip]
        { return tip; };
        col.add(uih::label("To " + action + ":", "small"));
        for (const auto& r : reasons) col.add(uih::wrapped("- " + r, width, "bad"));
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
        auto list = makeList("craft.list.refine", 640, 410);
        // Known recipes first; the ones still to learn after them, greyed (Stage 10).
        std::vector<const RecipeDef*> order;
        for (const auto& r : db.recipes())
            if (r.basic || m_game.recipes.contains(r.id)) order.push_back(&r);
        for (const auto& r : db.recipes())
            if (!r.basic && !m_game.recipes.contains(r.id)) order.push_back(&r);
        int shown = 0;
        int bestMax = 1;
        for (const RecipeDef* rp : order)
        {
            const RecipeDef& r = *rp;
            if (!searchTokens.empty())
            {
                std::string hay = r.name + " " + r.station + " " + r.skill;
                if (const SkillDef* sd = sdb.find(r.skill)) hay += " " + sd->name;
                for (const auto& in : r.inputs) hay += " " + db.displayName(in.item);
                for (const auto& out : r.outputs) hay += " " + db.displayName(out.item);
                const StackItemDef* outDef = r.outputs.empty() ? nullptr : db.item(r.outputs.front().item);
                for (const auto& in : r.addIns)
                {
                    hay += " " + db.displayName(in.item);
                    if (const ItemVariant* v = outDef ? outDef->variant(in.variant) : nullptr) hay += " " + v->name;
                }
                if (!matchesTokens(hay, searchTokens)) continue;
            }
            ++shown;
            const bool known = r.basic || m_game.recipes.contains(r.id);
            auto& chosen = m_game.addIns[r.id];
            std::erase_if(chosen, [&](const std::string& item)
            { return !r.addIn(item); });
            if (haveMatsOnly)
            {
                if (!known)
                {
                    --shown;
                    continue;
                }
                std::map<std::string, u32> needOne;
                for (const auto& in : r.inputs) needOne[in.item] += in.count;
                for (const auto& item : chosen)
                    if (const auto* a = r.addIn(item)) needOne[a->item] += a->count;
                bool affordOne = true;
                for (const auto& [item, n] : needOne)
                    if (inv.count(item) < n) affordOne = false;
                if (!affordOne)
                {
                    --shown;
                    continue;
                }
            }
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
            const bool skilled = needSkill(*card, r.skill, r.minLevel);
            const u32 uqty = static_cast<u32>(qty);
            for (const auto& in : r.inputs)
            {
                auto [l, have] = needLine(in.item, in.count * uqty);
                (void)have;
                card->add(std::move(l));
            }
            // Add-ins (Stage 10; docs/ITEMS_AND_CRAFTING.md#add-ins): click to put one in or take it out.
            std::vector<std::string> variants;
            std::vector<const RecipeDef::AddIn*> addInPtrs;
            if (!r.addIns.empty())
            {
                card->add(uih::label(std::format("Add-ins: {} of {} chosen (optional)", chosen.size(), r.addInSlots), "small"));
                const StackItemDef* outDef = db.item(r.outputs.front().item);
                for (const auto& in : r.addIns)
                {
                    const bool on = chosen.contains(in.item);
                    const ItemVariant* v = outDef ? outDef->variant(in.variant) : nullptr;
                    const u32 needed = in.count * (on ? uqty : 1u);
                    std::string text = std::format("{} {} x {}  (have {})", on ? "[x]" : "[ ]", needed, db.displayName(in.item), inv.count(in.item));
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
                        variants.push_back(in.variant);
                        addInPtrs.push_back(&in);
                    }
                }
            }
            const std::string variant = ItemDatabase::joinVariant(variants);
            std::map<std::string, u32> perCraftNeed;
            for (const auto& in : r.inputs) perCraftNeed[in.item] += in.count;
            for (const auto* a : addInPtrs) perCraftNeed[a->item] += a->count;

            int maxMake = 999;
            for (const auto& [item, n] : perCraftNeed)
                if (n > 0) maxMake = std::min(maxMake, static_cast<int>(inv.count(item) / n));
            if (maxMake > 0)
            {
                Inventory maxProbe = inv;
                int fit = 0;
                while (fit < maxMake && refine(maxProbe, db, r, addInPtrs).ok) ++fit;
                maxMake = fit;
            }
            if (stationNearby(r.station) && skilled) bestMax = std::max(bestMax, maxMake);

            std::vector<std::string> reasons;
            if (auto st = stationRequirement(r.station); !st.empty()) reasons.push_back(std::move(st));
            if (!skilled)
            {
                const SkillDef* sd = sdb.find(r.skill);
                reasons.push_back(std::format("Raise {} to level {} (currently {})", sd ? sd->name : r.skill, r.minLevel, skillLevel(r.skill)));
            }
            bool haveAllInputs = true;
            for (const auto& [item, nPer] : perCraftNeed)
            {
                const u32 n = nPer * uqty;
                if (inv.count(item) < n)
                {
                    haveAllInputs = false;
                    std::string line = std::format("Get {} more {} (have {} of {})", n - inv.count(item), db.displayName(item), inv.count(item), n);
                    if (qty > 1 && maxMake > 0) line += std::format(" — enough for x{}", maxMake);
                    reasons.push_back(std::move(line));
                }
            }
            if (haveAllInputs && maxMake < qty)
            {
                std::string line = "Free up space in your bag for the crafted output";
                if (maxMake > 0) line += std::format(" (room for x{})", maxMake);
                reasons.push_back(std::move(line));
            }
            std::string outs;
            for (size_t i = 0; i < r.outputs.size(); ++i)
                outs += (outs.empty() ? "" : ", ") + std::to_string(r.outputs[i].count * uqty) + " x " + db.displayName(r.outputs[i].item, i == 0 ? variant : std::string());
            auto foot = uih::row(10);
            std::vector<std::string> strs{r.id};
            strs.insert(strs.end(), chosen.begin(), chosen.end());
            const std::string btnLabel = qty > 1 ? std::format("Craft x{}", qty) : "Craft";
            auto craft = uih::button(btnLabel, [this, strs, qty, skill = r.skill]
            {
                if (const u32 req = sendAction(net::ActionKind::Refine, {qty}, strs))
                    m_game.pendingCraftAnim[req] = std::string(model::craftClipForSkill(skill));
            });
            ui::Node* craftBtn = craft.get();
            foot->add(std::move(craft));
            if (maxMake > 1 && maxMake != qty)
            {
                auto setMax = uih::button(std::format("Max ({})", maxMake), [setQtyText, maxMake]
                { setQtyText(maxMake); }, "tab");
                setMax->tooltip = std::format("Set Qty to {}", maxMake);
                foot->add(std::move(setMax));
            }
            foot->add(uih::label("-> " + outs, "small"));
            if (const std::string x = xpText(r.skill, r.xp * uqty, r.minLevel); !x.empty()) foot->add(uih::label(x, "small"));
            card->add(std::move(foot));
            const std::string actionTitle = qty > 1 ? std::format("craft {} x {}", qty, r.name) : "craft " + r.name;
            explainBlockers(*card, *craftBtn, actionTitle, reasons, 600.0f);
            list->add(std::move(card));
        }
        if (shown == 0)
            list->add(uih::label(haveMatsOnly && searchTokens.empty() ? "No recipes you currently have materials for." :
                    haveMatsOnly ? "No recipes matching \"" + searchQuery + "\" that you have materials for." :
                                   "No recipes match \"" + searchQuery + "\".",
                "small"));
        m_uiCache.craftMaxAvailable = bestMax;
        body->add(std::move(list));
    }
    else if (tab == "parts")
    {
        if (m_game.partId.empty() && !db.parts().empty()) m_game.partId = db.parts().front().id;
        const PartDef* part = db.part(m_game.partId);
        auto canAffordPartMat = [&](const PartDef& p, const MaterialDef& m)
        { return p.accepts(m.category) && !m.item.empty() && inv.count(m.item) >= static_cast<u32>(p.cost); };
        auto parts = makeList("craft.list.parts", 190, 410);
        int shownParts = 0;
        for (const auto& p : db.parts())
        {
            if (haveMatsOnly)
            {
                bool anyMat = false;
                for (const auto& m : db.materials())
                    if (canAffordPartMat(p, m) && (searchTokens.empty() || matchesTokens(p.name + " " + m.name + " " + db.displayName(m.item), searchTokens)))
                        anyMat = true;
                if (!anyMat) continue;
            }
            else if (!searchTokens.empty())
            {
                std::string hay = p.name;
                for (const auto& m : db.materials())
                    if (p.accepts(m.category)) hay += " " + m.name + " " + db.displayName(m.item);
                if (!matchesTokens(hay, searchTokens)) continue;
            }
            ++shownParts;
            parts->add(choice(p.name, p.id == m_game.partId, [this, id = p.id]
            { m_game.partId = id; }));
        }
        if (shownParts == 0)
            parts->add(uih::wrapped(haveMatsOnly && searchTokens.empty() ? "No parts you currently have materials for." :
                    haveMatsOnly ? "No matching parts you have materials for." :
                                   "No parts match \"" + searchQuery + "\".",
                175, "small"));
        body->add(std::move(parts));

        auto mats = makeList("craft.list.mats", 190, 410);
        const MaterialDef* mat = db.material(m_game.materialId);
        if (part)
        {
            std::vector<std::string> matTokens;
            const std::string partLow = lowerAscii(part->name);
            for (const auto& t : searchTokens)
                if (partLow.find(t) == std::string::npos) matTokens.push_back(t);
            int shownMats = 0;
            for (const auto& m : db.materials())
                if (part->accepts(m.category))
                {
                    if (haveMatsOnly && !canAffordPartMat(*part, m)) continue;
                    if (!matTokens.empty() && !matchesTokens(m.name + " " + db.displayName(m.item), matTokens)) continue;
                    ++shownMats;
                    const SkillDef* s = sdb.partSkill(nameOf(m.category));
                    const int need = sdb.tierLevel(m.tier);
                    // The skill level it needs, in place of the tier where there is one (the details say whether it's met).
                    const std::string req = s && need > 1 ? std::format("{} {}", s->name, need) : std::format("tier {}", m.tier);
                    mats->add(choice(std::format("{}  ({})", m.name, req), mat && m.id == mat->id, [this, id = m.id]
                    { m_game.materialId = id; }));
                }
            if (shownMats == 0 && (haveMatsOnly || !matTokens.empty()))
                mats->add(uih::wrapped(haveMatsOnly ? "No materials in bag for " + part->name + "." : "No matching materials for " + part->name + ".", 175, "small"));
        }
        body->add(std::move(mats));
        auto detail = makeList("craft.list.parts_detail", 230, 410, 4);
        if (part && mat && part->accepts(mat->category))
        {
            const auto lines = describeSlot(ItemStack{part->id, mat->id, 1});
            for (size_t i = 0; i < lines.size(); ++i) detail->add(uih::wrapped(lines[i], 220, i == 0 ? "heading" : "small"));
            detail->add(uih::label(qty > 1 ? std::format("Costs (x{}):", qty) : "Costs:", "heading"));
            const u32 unitCost = static_cast<u32>(part->cost);
            const u32 cost = unitCost * static_cast<u32>(qty);
            auto [l, have] = needLine(mat->item, cost);
            detail->add(std::move(l));
            bool skilled = true;
            const SkillDef* partSkill = sdb.partSkill(nameOf(mat->category));
            const int need = sdb.tierLevel(mat->tier);
            if (partSkill)
            {
                skilled = needSkill(*detail, partSkill->id, need);
                if (const std::string x = xpText(partSkill->id, sdb.partXpPerTier() * static_cast<u32>(std::max(1, mat->tier)) * static_cast<u32>(qty), need); !x.empty())
                    detail->add(uih::label(x, "small"));
            }
            int maxMake = 0;
            if (!mat->item.empty() && unitCost > 0)
            {
                Inventory maxProbe = inv;
                while (maxMake < 999 && craftPart(maxProbe, db, part->id, mat->id).ok) ++maxMake;
            }
            m_uiCache.craftMaxAvailable = std::max(1, maxMake);

            std::vector<std::string> reasons;
            if (auto st = stationRequirement("workbench"); !st.empty()) reasons.push_back(std::move(st));
            if (!skilled && partSkill)
                reasons.push_back(std::format("Raise {} to level {} (currently {})", partSkill->name, need, skillLevel(partSkill->id)));
            if (mat->item.empty()) reasons.push_back(mat->name + " cannot be crafted into parts");
            else if (!have)
            {
                std::string line = std::format("Get {} more {} (refine or gather it)", cost - inv.count(mat->item), db.displayName(mat->item));
                if (qty > 1 && maxMake > 0) line += std::format(" — enough for x{}", maxMake);
                reasons.push_back(std::move(line));
            }
            else if (maxMake < qty)
            {
                std::string line = "Free up space in your bag";
                if (maxMake > 0) line += std::format(" (room for x{})", maxMake);
                reasons.push_back(std::move(line));
            }
            const std::string btnLabel = qty > 1 ? std::format("Craft part x{}", qty) : "Craft part";
            auto craft = uih::button(btnLabel, [this, p = part->id, m = mat->id, qty, skill = partSkill ? partSkill->id : std::string("carpentry")]
            {
                if (const u32 req = sendAction(net::ActionKind::CraftPart, {qty}, {p, m}))
                    m_game.pendingCraftAnim[req] = std::string(model::craftClipForSkill(skill));
            });
            ui::Node* craftBtn = craft.get();
            detail->add(std::move(craft));
            explainBlockers(*detail, *craftBtn, qty > 1 ? std::format("craft {} parts", qty) : "craft part", reasons, 218.0f);
        }
        else
        {
            detail->add(uih::wrapped("Choose a part on the left, then pick a material in the middle column to see its cost.", 220, "small"));
            auto craft = uih::button("Craft part", {});
            ui::Node* craftBtn = craft.get();
            detail->add(std::move(craft));
            std::vector<std::string> reasons;
            if (!part) reasons.push_back("Select a part in the left column");
            else reasons.push_back("Select a material for " + part->name + " in the middle column");
            if (auto st = stationRequirement("workbench"); !st.empty()) reasons.push_back(std::move(st));
            explainBlockers(*detail, *craftBtn, "craft part", reasons, 218.0f);
        }
        body->add(std::move(detail));
    }
    else if (tab == "assemble")
    {
        if (m_game.gearId.empty() && !db.gearTemplates().empty()) m_game.gearId = db.gearTemplates().front().id;
        auto hasPartsForGear = [&](const GearDef& g)
        {
            auto fill = [&](auto& self, size_t idx, u64 usedMask) -> bool
            {
                if (idx >= g.parts.size()) return true;
                const auto& ps = g.parts[idx];
                if (ps.optional) return self(self, idx + 1, usedMask);
                for (int b = 0; b < kInventorySlots; ++b)
                {
                    if (usedMask & (1ull << b)) continue;
                    const auto* st = std::get_if<ItemStack>(&inv.at(b));
                    if (st && st->count > 0 && std::find(ps.accepts.begin(), ps.accepts.end(), st->item) != ps.accepts.end())
                        if (self(self, idx + 1, usedMask | (1ull << b))) return true;
                }
                return false;
            };
            return fill(fill, 0, 0);
        };
        auto gears = makeList("craft.list.gears", 200, 410);
        int shownGears = 0;
        for (const auto& g : db.gearTemplates())
        {
            if (haveMatsOnly && !hasPartsForGear(g)) continue;
            if (!searchTokens.empty())
            {
                std::string hay = g.name + " " + equipSlotName(equipIndexFor(g.slot));
                for (const auto& ps : g.parts)
                    for (const auto& a : ps.accepts) hay += " " + db.displayName(a);
                if (!matchesTokens(hay, searchTokens)) continue;
            }
            ++shownGears;
            gears->add(choice(std::format("{}  ({})", g.name, equipSlotName(equipIndexFor(g.slot))), g.id == m_game.gearId, [this, id = g.id]
            {
                    m_game.gearId = id;
                    m_game.assembleSlots.clear(); }));
        }
        if (shownGears == 0)
            gears->add(uih::wrapped(haveMatsOnly && searchTokens.empty() ? "No gear templates you have all required parts for." :
                    haveMatsOnly ? "No matching gear templates you have parts for." :
                                   "No gear templates match \"" + searchQuery + "\".",
                185, "small"));
        body->add(std::move(gears));
        const GearDef* gd = db.gear(m_game.gearId);
        auto detail = makeList("craft.list.assemble_detail", 430, 410, 5);
        if (gd)
        {
            m_game.assembleSlots.resize(gd->parts.size(), -1);
            GearInstance preview;
            preview.gear = gd->id;
            std::vector<std::string> reasons;
            std::vector<int> usedSlots;
            bool allRequiredChosen = true;
            for (size_t i = 0; i < gd->parts.size(); ++i)
            {
                const auto& ps = gd->parts[i];
                const std::string slotName = statLabel(ps.name);
                int& sel = m_game.assembleSlots[i];
                const auto* cur = Inventory::isBag(sel) ? std::get_if<ItemStack>(&inv.at(sel)) : nullptr;
                if (cur && std::find(ps.accepts.begin(), ps.accepts.end(), cur->item) == ps.accepts.end())
                {
                    sel = -1;
                    cur = nullptr;
                }
                int candidates = 0;
                for (int b = 0; b < kInventorySlots; ++b)
                    if (const auto* st = std::get_if<ItemStack>(&inv.at(b)); st && std::find(ps.accepts.begin(), ps.accepts.end(), st->item) != ps.accepts.end())
                        ++candidates;
                std::string heading = slotName;
                if (ps.optional) heading += "  (optional)";
                else if (!cur && candidates > 0) heading += "  (click a part below)";
                detail->add(uih::label(std::move(heading), "heading"));
                // The bag's parts that fit this slot, as slots to click.
                auto row = uih::row(4);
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
                    }
                std::string accepted;
                for (const auto& a : ps.accepts) accepted += (accepted.empty() ? "" : " or ") + db.displayName(a);
                if (!candidates)
                {
                    if (ps.optional) row->add(uih::wrapped("None in bag (optional: " + accepted + ")", 410, "small"));
                    else row->add(uih::wrapped("No fitting part in bag — craft " + accepted + " in the Parts tab", 410, "bad"));
                }
                detail->add(std::move(row));
                if (cur)
                {
                    if (std::find(usedSlots.begin(), usedSlots.end(), sel) != usedSlots.end())
                    {
                        allRequiredChosen = false;
                        reasons.push_back(std::format("Split your {} stack in the bag so each slot uses a separate stack", db.displayName(cur->item, cur->variant)));
                    }
                    else
                    {
                        usedSlots.push_back(sel);
                        preview.parts.push_back({ps.name, cur->item, cur->variant});
                        if (cur->count < static_cast<u32>(qty))
                            reasons.push_back(std::format("Selected {} stack only has {} (need {} for x{})", db.displayName(cur->item, cur->variant), cur->count, qty, qty));
                    }
                }
                else if (!ps.optional)
                {
                    allRequiredChosen = false;
                    if (candidates > 0) reasons.push_back("Click a " + slotName + " icon above to select which part to use");
                    else reasons.push_back("Craft " + accepted + " in the Parts tab for the " + slotName + " slot");
                }
            }
            if (auto st = stationRequirement("workbench"); !st.empty()) reasons.push_back(std::move(st));
            if (allRequiredChosen)
            {
                Inventory maxProbe = inv;
                int maxMake = 0;
                while (maxMake < kInventorySlots && assemble(maxProbe, db, gd->id, m_game.assembleSlots, static_cast<u64>(maxMake + 1), 0).ok) ++maxMake;
                m_uiCache.craftMaxAvailable = std::max(1, maxMake);
                if (reasons.empty() && maxMake < qty)
                {
                    std::string line = qty > 1 ? std::format("Free up space in your bag for {} x {}", qty, gd->name) : "Free up a slot in your bag for the assembled " + gd->name;
                    if (maxMake > 0 && qty > 1) line += std::format(" (room for x{})", maxMake);
                    reasons.push_back(std::move(line));
                }
            }
            detail->add(uih::label("Preview", "heading"));
            std::vector<std::string> stats;
            for (const auto& [k, v] : gearStats(preview, db))
                if (std::abs(v) > 1e-6) stats.push_back(statLabel(k) + ": " + (v > 0 ? "+" : "") + formatStat(v));
            if (stats.empty()) detail->add(uih::label("(select parts above to preview stats)", "small"));
            for (const auto& l : stats) detail->add(uih::label(l, "small"));
            std::vector<i32> assembleArgs = m_game.assembleSlots;
            if (qty > 1) assembleArgs.push_back(qty);
            const std::string btnLabel = qty > 1 ? std::format("Assemble x{}", qty) : "Assemble";
            auto go = uih::button(btnLabel, [this, id = gd->id, args = std::move(assembleArgs)]
            {
                if (const u32 req = sendAction(net::ActionKind::Assemble, args, {id}))
                    m_game.pendingCraftAnim[req] = std::string(model::craftClipForSkill("carpentry"));
            });
            ui::Node* goBtn = go.get();
            detail->add(std::move(go));
            explainBlockers(*detail, *goBtn, qty > 1 ? std::format("assemble {} x {}", qty, gd->name) : "assemble " + gd->name, reasons, 412.0f);
        }
        body->add(std::move(detail));
    }
    else if (tab == "upgrade" || tab == "affix")
    {
        const auto refs = gearChoices();
        auto gearHaystack = [&](int ref)
        {
            std::string hay = gearName(ref);
            if (const GearInstance* gi = inv.gearAt(ref))
                if (const GearDef* gdef = db.gear(gi->gear))
                    hay += " " + gdef->name + " " + equipSlotName(equipIndexFor(gdef->slot));
            return hay;
        };
        auto runeHaystack = [&](const StackItemDef& d)
        {
            std::string hay = d.name;
            if (const AffixDef* ad = db.affix(d.affix)) hay += " " + ad->name;
            return hay;
        };
        bool anyGearMatch = false, anyRuneMatch = false;
        if (!searchTokens.empty() && tab == "affix")
        {
            for (int ref : refs)
                if (matchesTokens(gearHaystack(ref), searchTokens)) anyGearMatch = true;
            for (int b = 0; b < kInventorySlots; ++b)
            {
                const auto* st = std::get_if<ItemStack>(&inv.at(b));
                const StackItemDef* d = st ? db.item(st->item) : nullptr;
                if (d && d->category == ItemCategory::Rune && matchesTokens(runeHaystack(*d), searchTokens)) anyRuneMatch = true;
            }
        }
        const bool filterGear = !searchTokens.empty() && (tab == "upgrade" || anyGearMatch || !anyRuneMatch);
        const bool filterRunes = !searchTokens.empty() && tab == "affix" && (anyRuneMatch || !anyGearMatch);

        auto runeFitsGear = [&](const StackItemDef& d, const GearInstance& gi)
        {
            if (d.category != ItemCategory::Rune || static_cast<int>(gi.affixes.size()) >= kMaxAffixes) return false;
            const AffixDef* ad = db.affix(d.affix);
            const GearDef* gdef = db.gear(gi.gear);
            if (!ad || !gdef) return false;
            if (std::find(gi.affixes.begin(), gi.affixes.end(), ad->id) != gi.affixes.end()) return false;
            return ad->slots.empty() || std::find(ad->slots.begin(), ad->slots.end(), gdef->slot) != ad->slots.end();
        };
        auto gearHasMaterials = [&](int ref)
        {
            const GearInstance* gi = inv.gearAt(ref);
            if (!gi) return false;
            if (tab == "upgrade")
            {
                if (gi->upgrade >= kMaxUpgrade || gi->parts.empty()) return false;
                const MaterialDef* m = db.material(gi->parts.front().material);
                return m && !m->item.empty() && inv.count(m->item) >= upgradeCost(*gi);
            }
            for (int b = 0; b < kInventorySlots; ++b)
            {
                const auto* st = std::get_if<ItemStack>(&inv.at(b));
                const StackItemDef* d = st ? db.item(st->item) : nullptr;
                if (d && runeFitsGear(*d, *gi)) return true;
            }
            return false;
        };

        auto list = makeList(tab == "upgrade" ? "craft.list.upgrade_gear" : "craft.list.affix_gear", 300, 410);
        if (refs.empty()) list->add(uih::label("No gear yet.", "small"));
        else
        {
            int shownGear = 0;
            for (int ref : refs)
            {
                if (haveMatsOnly && !gearHasMaterials(ref)) continue;
                if (filterGear && !matchesTokens(gearHaystack(ref), searchTokens)) continue;
                ++shownGear;
                list->add(choice(gearName(ref), m_game.selectedGear == ref, [this, ref]
                { m_game.selectedGear = ref; }));
            }
            if (shownGear == 0)
                list->add(uih::wrapped(haveMatsOnly && searchTokens.empty() ?
                        (tab == "upgrade" ? "No gear you currently have upgrade materials for." : "No gear with compatible runes in your bag.") :
                        "No gear matches your current filters.",
                    285, "small"));
        }
        body->add(std::move(list));
        auto detail = makeList(tab == "upgrade" ? "craft.list.upgrade_detail" : "craft.list.affix_detail", 320, 410, 5);
        const GearInstance* g = inv.gearAt(m_game.selectedGear);
        if (tab == "upgrade")
        {
            if (!g)
            {
                detail->add(uih::label("Upgrade gear (+1 to +5)", "heading"));
                auto up = uih::button("Upgrade", {});
                ui::Node* upBtn = up.get();
                detail->add(std::move(up));
                std::vector<std::string> reasons;
                if (refs.empty()) reasons.push_back("Assemble or acquire a piece of gear first (Assemble tab)");
                else reasons.push_back("Select a piece of gear from the list on the left");
                if (auto st = stationRequirement("forge"); !st.empty()) reasons.push_back(std::move(st));
                explainBlockers(*detail, *upBtn, "upgrade", reasons, 305.0f);
            }
            else
            {
                const MaterialDef* m = g->parts.empty() ? nullptr : db.material(g->parts.front().material);
                if (g->upgrade >= kMaxUpgrade)
                {
                    detail->add(uih::label(std::format("Fully upgraded (+{}).", kMaxUpgrade), "good"));
                    auto up = uih::button("Upgrade", {});
                    up->enabled = false;
                    up->tooltip = "Already at maximum upgrade";
                    detail->add(std::move(up));
                }
                else if (!m || m->item.empty())
                {
                    auto up = uih::button("Upgrade", {});
                    ui::Node* upBtn = up.get();
                    detail->add(std::move(up));
                    explainBlockers(*detail, *upBtn, "upgrade", {"This gear has no base crafting material and cannot be upgraded at a forge"}, 305.0f);
                }
                else
                {
                    detail->add(uih::wrapped(std::format("+{} -> +{}  (stats x{:.2f} -> x{:.2f})", g->upgrade, g->upgrade + 1, 1.0 + 0.08 * g->upgrade, 1.0 + 0.08 * (g->upgrade + 1)), 305, "heading"));
                    detail->add(uih::label("Costs:", "small"));
                    const u32 cost = upgradeCost(*g);
                    auto [l, have] = needLine(m->item, cost);
                    detail->add(std::move(l));
                    const auto& award = sdb.upgradeAward();
                    const int need = sdb.upgradeLevel(g->upgrade + 1);
                    const bool skilled = needSkill(*detail, award.skill, need);
                    if (const std::string x = xpText(award.skill, award.xp, need); !x.empty()) detail->add(uih::label(x, "small"));
                    std::vector<std::string> reasons;
                    if (auto st = stationRequirement("forge"); !st.empty()) reasons.push_back(std::move(st));
                    if (!skilled)
                    {
                        const SkillDef* sd = sdb.find(award.skill);
                        reasons.push_back(std::format("Raise {} to level {} (currently {})", sd ? sd->name : award.skill, need, skillLevel(award.skill)));
                    }
                    if (!have)
                        reasons.push_back(std::format("Get {} more {} (have {} of {})", cost - inv.count(m->item), db.displayName(m->item), inv.count(m->item), cost));
                    auto up = uih::button("Upgrade", [this, ref = m_game.selectedGear]
                    {
                        if (const u32 req = sendAction(net::ActionKind::Upgrade, {ref}))
                            m_game.pendingCraftAnim[req] = std::string(model::craftClipForSkill("smithing"));
                    });
                    ui::Node* upBtn = up.get();
                    detail->add(std::move(up));
                    explainBlockers(*detail, *upBtn, "upgrade", reasons, 305.0f);
                }
            }
        }
        else
        {
            detail->add(uih::label(std::format("Runes (gear takes up to {} affixes)", kMaxAffixes), "heading"));
            if (g)
            {
                std::string curAffixes;
                for (const auto& aid : g->affixes)
                {
                    const AffixDef* ad = db.affix(aid);
                    curAffixes += (curAffixes.empty() ? "" : ", ") + (ad ? ad->name : aid);
                }
                detail->add(uih::wrapped(std::format("On gear: {} / {}{}", g->affixes.size(), kMaxAffixes, curAffixes.empty() ? "" : " (" + curAffixes + ")"), 305, "small"));
            }
            bool any = false;
            int shownRunes = 0;
            for (int b = 0; b < kInventorySlots; ++b)
            {
                const auto* st = std::get_if<ItemStack>(&inv.at(b));
                const StackItemDef* d = st ? db.item(st->item) : nullptr;
                if (!d || d->category != ItemCategory::Rune) continue;
                any = true;
                if (haveMatsOnly && g && !runeFitsGear(*d, *g)) continue;
                if (filterRunes && !matchesTokens(runeHaystack(*d), searchTokens)) continue;
                ++shownRunes;
                detail->add(choice(std::format("{}  x{}", d->name, st->count), m_game.selectedRune == b, [this, b]
                { m_game.selectedRune = b; }));
            }
            if (!any) detail->add(uih::wrapped("No runes in your bag.", 305, "small"));
            else if (shownRunes == 0)
                detail->add(uih::wrapped(haveMatsOnly && g ? "No compatible runes in bag for the selected gear." : "No runes match \"" + searchQuery + "\".", 305, "small"));
            const auto* runeStack = Inventory::isBag(m_game.selectedRune) ? std::get_if<ItemStack>(&inv.at(m_game.selectedRune)) : nullptr;
            const StackItemDef* runeDef = runeStack ? db.item(runeStack->item) : nullptr;
            if (runeDef && runeDef->category != ItemCategory::Rune) runeDef = nullptr;
            const AffixDef* affix = runeDef ? db.affix(runeDef->affix) : nullptr;
            const GearDef* gd = g ? db.gear(g->gear) : nullptr;
            std::vector<std::string> reasons;
            if (!g)
            {
                if (refs.empty()) reasons.push_back("Assemble or acquire a piece of gear first (Assemble tab)");
                else reasons.push_back("Select a piece of gear from the list on the left");
            }
            else if (static_cast<int>(g->affixes.size()) >= kMaxAffixes)
            {
                reasons.push_back(std::format("This gear already has the maximum {} runes", kMaxAffixes));
            }
            if (!any) reasons.push_back("Craft a rune at a runeforge (Refine tab) or find one in a chest");
            else if (!runeDef) reasons.push_back("Select a rune from the list above");
            else if (g && affix)
            {
                if (std::find(g->affixes.begin(), g->affixes.end(), affix->id) != g->affixes.end())
                    reasons.push_back("This gear already has the " + affix->name + " affix");
                if (gd && !affix->slots.empty() && std::find(affix->slots.begin(), affix->slots.end(), gd->slot) == affix->slots.end())
                {
                    std::string fits;
                    for (EquipSlot sl : affix->slots) fits += (fits.empty() ? "" : ", ") + std::string(equipSlotName(equipIndexFor(sl)));
                    reasons.push_back(std::format("{} only fits {} (selected gear is {})", runeDef->name, fits, equipSlotName(equipIndexFor(gd->slot))));
                }
            }
            if (auto st = stationRequirement("runeforge"); !st.empty()) reasons.push_back(std::move(st));
            auto apply = uih::button("Apply rune", [this]
            {
                if (const u32 req = sendAction(net::ActionKind::Affix, {m_game.selectedGear, m_game.selectedRune}))
                    m_game.pendingCraftAnim[req] = std::string(model::craftClipForSkill("enchanting"));
            });
            ui::Node* applyBtn = apply.get();
            detail->add(std::move(apply));
            explainBlockers(*detail, *applyBtn, "apply rune", reasons, 305.0f);
        }
        body->add(std::move(detail));
    }
    if (ui::Node* maxBtn = root->find("craft.qty.max")) maxBtn->enabled = m_uiCache.craftMaxAvailable > 1 && qty != m_uiCache.craftMaxAvailable;
}

} // namespace bq::client
