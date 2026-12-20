#include "bq/items/Crafting.h"

#include "bq/script/ScriptHost.h"

#include <algorithm>
#include <map>
#include <set>

namespace bq
{

CraftResult refine(Inventory& inv, const ItemDatabase& db, const RecipeDef& r, const std::vector<const RecipeDef::AddIn*>& addIns)
{
    // Everything it takes: the inputs, then the add-ins (one item may be both).
    std::map<std::string, u32> need;
    for (const auto& in : r.inputs) need[in.item] += in.count;
    std::vector<std::string> variants;
    for (const RecipeDef::AddIn* a : addIns)
    {
        need[a->item] += a->count;
        variants.push_back(a->variant);
    }
    for (const auto& [item, n] : need)
        if (inv.count(item) < n) return CraftResult::fail("missing " + std::to_string(n) + " x " + db.displayName(item));
    const std::string variant = ItemDatabase::joinVariant(variants);
    auto outputs = [&](size_t i)
    { return ItemStack{r.outputs[i].item, i == 0 ? variant : std::string(), r.outputs[i].count}; };
    // Make sure the outputs fit before consuming anything.
    Inventory probe = inv;
    for (const auto& [item, n] : need) probe.take(item, {}, n);
    for (size_t i = 0; i < r.outputs.size(); ++i)
        if (probe.add(outputs(i), db) > 0) return CraftResult::fail("not enough bag space");
    for (const auto& [item, n] : need) inv.take(item, {}, n);
    for (size_t i = 0; i < r.outputs.size(); ++i) inv.add(outputs(i), db);
    return {true, {}, db.displayName(r.outputs.front().item, variant)};
}

CraftResult craftPart(Inventory& inv, const ItemDatabase& db, const std::string& partId, const std::string& materialId)
{
    const PartDef* p = db.part(partId);
    const MaterialDef* m = db.material(materialId);
    if (!p || !m) return CraftResult::fail("unknown part or material");
    if (!p->accepts(m->category)) return CraftResult::fail(p->name + " can't be made of " + m->name);
    if (m->item.empty()) return CraftResult::fail(m->name + " has no crafting item");
    if (inv.count(m->item) < static_cast<u32>(p->cost))
        return CraftResult::fail("needs " + std::to_string(p->cost) + " x " + db.displayName(m->item));
    Inventory probe = inv;
    probe.take(m->item, {}, static_cast<u32>(p->cost));
    if (probe.add({partId, materialId, 1}, db) > 0) return CraftResult::fail("not enough bag space");
    inv.take(m->item, {}, static_cast<u32>(p->cost));
    inv.add({partId, materialId, 1}, db);
    return {true, {}, db.displayName(partId, materialId)};
}

CraftResult assemble(Inventory& inv, const ItemDatabase& db, const std::string& gearId, const std::vector<int>& partSlots, u64 uid, int upgrade)
{
    const GearDef* g = db.gear(gearId);
    if (!g) return CraftResult::fail("unknown gear");
    if (partSlots.size() != g->parts.size()) return CraftResult::fail("choose one part per slot");
    GearInstance out;
    out.uid = uid;
    out.gear = gearId;
    out.upgrade = std::clamp(upgrade, 0, kMaxUpgrade);
    std::vector<int> used;
    for (size_t i = 0; i < g->parts.size(); ++i)
    {
        const auto& slot = g->parts[i];
        const int ref = partSlots[i];
        if (ref < 0)
        {
            if (!slot.optional) return CraftResult::fail(slot.name + " is required");
            continue;
        }
        if (!Inventory::isBag(ref) || std::find(used.begin(), used.end(), ref) != used.end()) return CraftResult::fail("invalid part slot");
        const auto* st = std::get_if<ItemStack>(&inv.at(ref));
        if (!st || std::find(slot.accepts.begin(), slot.accepts.end(), st->item) == slot.accepts.end())
            return CraftResult::fail(slot.name + " needs one of: " + [&]
            {
                std::string s;
                for (const auto& a : slot.accepts) s += (s.empty() ? "" : ", ") + db.displayName(a);
                return s; }());
        out.parts.push_back({slot.name, st->item, st->variant});
        used.push_back(ref);
    }
    // Consume one of each part, then place the gear (a consumed stack may free a slot).
    for (const auto& p : out.parts) inv.take(p.part, p.material, 1);
    if (!inv.addGear(out))
    {
        for (const auto& p : out.parts) inv.add({p.part, p.material, 1}, db); // roll back
        return CraftResult::fail("not enough bag space");
    }
    std::string name = g->name;
    if (!out.parts.empty())
    {
        if (const auto* m = db.material(out.parts.front().material)) name = m->name + " " + name;
    }
    return {true, {}, name};
}

u32 upgradeCost(const GearInstance& g) { return static_cast<u32>(2 + g.upgrade); }

CraftResult upgrade(Inventory& inv, const ItemDatabase& db, int gearRef)
{
    GearInstance* g = inv.gearAt(gearRef);
    if (!g) return CraftResult::fail("select a piece of gear");
    if (g->upgrade >= kMaxUpgrade) return CraftResult::fail("already at +" + std::to_string(kMaxUpgrade));
    if (g->parts.empty()) return CraftResult::fail("gear has no parts");
    const MaterialDef* m = db.material(g->parts.front().material);
    if (!m || m->item.empty()) return CraftResult::fail("this material can't be upgraded");
    const u32 cost = upgradeCost(*g);
    if (!inv.take(m->item, {}, cost)) return CraftResult::fail("needs " + std::to_string(cost) + " x " + db.displayName(m->item));
    ++g->upgrade;
    inv.set(gearRef, *g); // mark dirty
    return {true, {}, "+" + std::to_string(g->upgrade)};
}

CraftResult applyAffix(Inventory& inv, const ItemDatabase& db, int gearRef, int runeRef)
{
    GearInstance* g = inv.gearAt(gearRef);
    if (!g) return CraftResult::fail("select a piece of gear");
    const auto* rune = std::get_if<ItemStack>(&inv.at(runeRef));
    const StackItemDef* runeDef = rune ? db.item(rune->item) : nullptr;
    if (!runeDef || runeDef->category != ItemCategory::Rune) return CraftResult::fail("select a rune");
    const AffixDef* a = db.affix(runeDef->affix);
    if (!a) return CraftResult::fail("unknown affix");
    if (db.setOfAffix(a->id)) return CraftResult::fail(a->name + " comes only from the Artificer"); // Stage 14
    if (static_cast<int>(g->affixes.size()) >= kMaxAffixes) return CraftResult::fail("already has " + std::to_string(kMaxAffixes) + " affixes");
    if (std::find(g->affixes.begin(), g->affixes.end(), a->id) != g->affixes.end()) return CraftResult::fail("already " + a->name);
    const GearDef* gd = db.gear(g->gear);
    if (gd && !a->slots.empty() && std::find(a->slots.begin(), a->slots.end(), gd->slot) == a->slots.end())
        return CraftResult::fail(a->name + " doesn't fit this kind of gear");
    const std::string runeId = rune->item;
    g->affixes.push_back(a->id);
    GearInstance copy = *g;
    inv.set(gearRef, copy);
    inv.take(runeId, {}, 1);
    return {true, {}, a->name};
}

StatMap gearStats(const GearInstance& g, const ItemDatabase& db)
{
    StatMap s;
    if (const GearDef* gd = db.gear(g.gear))
        for (const auto& [k, v] : gd->stats) s[k] += v;
    for (const auto& p : g.parts)
    {
        const PartDef* pd = db.part(p.part);
        const MaterialDef* m = db.material(p.material);
        if (!pd || !m) continue;
        for (const auto& [k, v] : pd->stats) s[k] += v * m->multiplier;
        for (const auto& [k, v] : m->bonus) s[k] += v;
    }
    const double scale = 1.0 + 0.08 * g.upgrade;
    for (auto& [k, v] : s) v *= scale;
    for (const auto& id : g.affixes)
        if (const AffixDef* a = db.affix(id))
            for (const auto& [k, v] : a->flat) s[k] += v;
    return s;
}

std::map<std::string, int> setPieces(const Inventory& inv, const ItemDatabase& db)
{
    std::map<std::string, int> out;
    if (db.sets().empty()) return out;
    for (const GearInstance* g : inv.equipped())
    {
        std::set<std::string> counted; // a piece counts once for a set
        for (const auto& id : g->affixes)
            if (const SetDef* s = db.setOfAffix(id); s && counted.insert(s->id).second) ++out[s->id];
    }
    return out;
}

std::vector<std::pair<const SetDef*, const SetBonus*>> activeSetBonuses(const Inventory& inv, const ItemDatabase& db)
{
    std::vector<std::pair<const SetDef*, const SetBonus*>> out;
    for (const auto& [id, n] : setPieces(inv, db))
        if (const SetDef* s = db.set(id))
            for (const auto& b : s->bonuses)
                if (n >= b.pieces) out.emplace_back(s, &b);
    return out;
}

StatMap playerStats(const StatMap& base, const Inventory& inv, const ItemDatabase& db, script::ScriptHost* scripts)
{
    StatMap total = base, percent;
    const auto gear = inv.equipped();
    for (const GearInstance* g : gear)
    {
        for (const auto& [k, v] : gearStats(*g, db)) total[k] += v;
        for (const auto& id : g->affixes)
            if (const AffixDef* a = db.affix(id))
                for (const auto& [k, v] : a->percent) percent[k] += v;
    }
    // Stage 14: set bonuses, each whose piece count is worn.
    const auto pieces = setPieces(inv, db);
    const auto active = activeSetBonuses(inv, db);
    for (const auto& [s, b] : active)
    {
        for (const auto& [k, v] : b->flat) total[k] += v;
        for (const auto& [k, v] : b->percent) percent[k] += v;
    }
    for (auto& [k, v] : total) v *= 1.0 + (percent.contains(k) ? percent.at(k) : 0.0);
    if (scripts)
    {
        for (const GearInstance* g : gear)
        {
            const GearDef* gd = db.gear(g->gear);
            const script::ScriptTable ctx{{"gear", g->gear}, {"upgrade", static_cast<double>(g->upgrade)}};
            if (gd && !gd->script.empty()) scripts->callHook(gd->script, "modifyStats", ctx, total);
            for (const auto& id : g->affixes)
                if (const AffixDef* a = db.affix(id); a && !a->script.empty()) scripts->callHook(a->script, "modifyStats", ctx, total);
        }
        for (const auto& [s, b] : active)
            if (!b->script.empty())
            {
                const script::ScriptTable ctx{{"set", s->id}, {"pieces", static_cast<double>(pieces.at(s->id))}, {"bonus", static_cast<double>(b->pieces)}};
                scripts->callHook(b->script, "modifyStats", ctx, total);
            }
    }
    clampPlayerStats(total);
    return total;
}

void clampPlayerStats(StatMap& total)
{
    // Keep movement sane whatever scripts do.
    if (total.contains("move_speed")) total["move_speed"] = std::clamp(total["move_speed"], 0.2, 3.0);
    if (total.contains("jump_power")) total["jump_power"] = std::clamp(total["jump_power"], 0.5, 2.0);
    if (total.contains("gather_speed")) total["gather_speed"] = std::clamp(total["gather_speed"], 0.1, 10.0);
}

u32 playerGlow(const Inventory& inv, const ItemDatabase& db)
{
    for (const GearInstance* g : inv.equipped())
        for (const auto& id : g->affixes)
            if (const AffixDef* a = db.affix(id); a && a->glow) return *a->glow;
    return 0;
}

bool hasWeaponFor(const Inventory& inv, const ItemDatabase& db, std::string_view weapon)
{
    if (weapon.empty()) return true;
    auto kindAt = [&](int ref) -> std::string
    {
        const GearInstance* g = inv.gearAt(ref);
        const GearDef* gd = g ? db.gear(g->gear) : nullptr;
        return gd ? gd->weapon : std::string();
    };
    const std::string main = kindAt(kEquipBase + 0), off = kindAt(kEquipBase + 1);
    if (weapon == "melee") return main.empty() || main == "melee" || main == "dagger"; // Stage 14: daggers are melee weapons too
    if (weapon == "shield") return off == "shield";
    return main == weapon;
}

const char* basicAttackFor(const Inventory& inv, const ItemDatabase& db)
{
    if (hasWeaponFor(inv, db, "bow")) return "shoot";
    if (hasWeaponFor(inv, db, "staff")) return "bolt";
    return "strike";
}

std::string equippedTool(const Inventory& inv, const ItemDatabase& db)
{
    if (const GearInstance* g = inv.gearAt(kEquipBase + 0))
        if (const GearDef* gd = db.gear(g->gear)) return gd->tool;
    return {};
}

} // namespace bq
