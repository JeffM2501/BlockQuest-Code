#include "bq/items/Inventory.h"

#include <algorithm>
#include <cmath>

namespace bq
{

int equipIndexFor(EquipSlot slot, bool second)
{
    switch (slot)
    {
        case EquipSlot::Weapon: return 0;
        case EquipSlot::Offhand: return 1;
        case EquipSlot::Helm: return 2;
        case EquipSlot::Chest: return 3;
        case EquipSlot::Legs: return 4;
        case EquipSlot::Boots: return 5;
        case EquipSlot::Ring: return second ? 7 : 6;
        case EquipSlot::Amulet: return 8;
        case EquipSlot::None: break;
    }
    return -1;
}

EquipSlot equipSlotForIndex(int i)
{
    static const EquipSlot slots[kEquipSlots] = {EquipSlot::Weapon, EquipSlot::Offhand, EquipSlot::Helm, EquipSlot::Chest, EquipSlot::Legs,
        EquipSlot::Boots, EquipSlot::Ring, EquipSlot::Ring, EquipSlot::Amulet};
    return i >= 0 && i < kEquipSlots ? slots[i] : EquipSlot::None;
}

const char* equipSlotName(int i)
{
    static const char* names[kEquipSlots] = {"Weapon", "Offhand", "Helm", "Chest", "Legs", "Boots", "Ring", "Ring", "Amulet"};
    return i >= 0 && i < kEquipSlots ? names[i] : "?";
}

const SlotContent& Inventory::at(int ref) const
{
    static const SlotContent empty;
    if (isBag(ref)) return m_bag[static_cast<size_t>(ref)];
    if (isEquip(ref)) return m_equip[static_cast<size_t>(ref - kEquipBase)];
    return empty;
}

SlotContent& Inventory::at(int ref)
{
    if (isEquip(ref)) return m_equip[static_cast<size_t>(ref - kEquipBase)];
    return m_bag[static_cast<size_t>(std::clamp(ref, 0, kInventorySlots - 1))];
}

void Inventory::set(int ref, SlotContent c)
{
    if (!valid(ref)) return;
    at(ref) = std::move(c);
    m_dirty.insert(ref);
}

u32 Inventory::add(ItemStack s, const ItemDatabase& db)
{
    const u32 max = db.maxStack(s.item);
    for (int i = 0; i < kInventorySlots && s.count > 0; ++i)
    {
        auto* st = std::get_if<ItemStack>(&m_bag[static_cast<size_t>(i)]);
        if (!st || !st->sameKind(s) || st->count >= max) continue;
        const u32 n = std::min(max - st->count, s.count);
        st->count += n;
        s.count -= n;
        m_dirty.insert(i);
    }
    for (int i = 0; i < kInventorySlots && s.count > 0; ++i)
    {
        if (!std::holds_alternative<std::monostate>(m_bag[static_cast<size_t>(i)])) continue;
        ItemStack put = s;
        put.count = std::min(max, s.count);
        s.count -= put.count;
        m_bag[static_cast<size_t>(i)] = put;
        m_dirty.insert(i);
    }
    return s.count;
}

bool Inventory::addGear(GearInstance g)
{
    for (int i = 0; i < kInventorySlots; ++i)
        if (std::holds_alternative<std::monostate>(m_bag[static_cast<size_t>(i)]))
        {
            m_bag[static_cast<size_t>(i)] = std::move(g);
            m_dirty.insert(i);
            return true;
        }
    return false;
}

u32 Inventory::count(const std::string& item, const std::string& variant) const
{
    u32 n = 0;
    for (const auto& s : m_bag)
        if (const auto* st = std::get_if<ItemStack>(&s); st && st->item == item && st->variant == variant) n += st->count;
    return n;
}

bool Inventory::take(const std::string& item, const std::string& variant, u32 n)
{
    if (count(item, variant) < n) return false;
    for (int i = kInventorySlots - 1; i >= 0 && n > 0; --i)
    { // take from the back so the front of the bag keeps its stacks
        auto* st = std::get_if<ItemStack>(&m_bag[static_cast<size_t>(i)]);
        if (!st || st->item != item || st->variant != variant) continue;
        const u32 k = std::min(n, st->count);
        st->count -= k;
        n -= k;
        if (st->count == 0) m_bag[static_cast<size_t>(i)] = std::monostate{};
        m_dirty.insert(i);
    }
    return true;
}

int Inventory::freeBagSlots() const
{
    return static_cast<int>(std::count_if(m_bag.begin(), m_bag.end(), [](const SlotContent& s)
    { return std::holds_alternative<std::monostate>(s); }));
}

std::string Inventory::move(int from, int to, u32 n, const ItemDatabase& db)
{
    if (!isBag(from) || !isBag(to)) return "use equip/unequip for equipment slots";
    if (from == to) return {};
    SlotContent& a = at(from);
    SlotContent& b = at(to);
    if (std::holds_alternative<std::monostate>(a)) return "nothing to move";
    auto* sa = std::get_if<ItemStack>(&a);
    auto* sb = std::get_if<ItemStack>(&b);
    if (sa && n > 0 && n < sa->count)
    { // split
        if (std::holds_alternative<std::monostate>(b))
        {
            ItemStack part = *sa;
            part.count = n;
            sa->count -= n;
            b = part;
        }
        else if (sb && sb->sameKind(*sa))
        {
            const u32 k = std::min(n, db.maxStack(sa->item) - std::min(db.maxStack(sa->item), sb->count));
            sb->count += k;
            sa->count -= k;
        }
        else
        {
            return "target slot holds something else";
        }
    }
    else if (sa && sb && sa->sameKind(*sb))
    { // merge
        const u32 max = db.maxStack(sa->item);
        const u32 k = std::min(sa->count, max - std::min(max, sb->count));
        sb->count += k;
        sa->count -= k;
        if (sa->count == 0) a = std::monostate{};
    }
    else
    {
        std::swap(a, b);
    }
    m_dirty.insert(from);
    m_dirty.insert(to);
    return {};
}

std::string Inventory::equip(int from, const ItemDatabase& db)
{
    if (!isBag(from)) return "not a bag slot";
    auto* g = std::get_if<GearInstance>(&at(from));
    if (!g) return "only gear can be equipped";
    const GearDef* def = db.gear(g->gear);
    if (!def) return "unknown gear";
    int idx = equipIndexFor(def->slot);
    if (def->slot == EquipSlot::Ring && !std::holds_alternative<std::monostate>(m_equip[6]) &&
        std::holds_alternative<std::monostate>(m_equip[7]))
        idx = 7;
    std::swap(at(from), m_equip[static_cast<size_t>(idx)]);
    m_dirty.insert(from);
    m_dirty.insert(kEquipBase + idx);
    return {};
}

std::string Inventory::unequip(int ref)
{
    if (!isEquip(ref)) return "not an equipment slot";
    SlotContent& e = at(ref);
    if (std::holds_alternative<std::monostate>(e)) return "nothing equipped";
    for (int i = 0; i < kInventorySlots; ++i)
        if (std::holds_alternative<std::monostate>(m_bag[static_cast<size_t>(i)]))
        {
            std::swap(m_bag[static_cast<size_t>(i)], e);
            m_dirty.insert(i);
            m_dirty.insert(ref);
            return {};
        }
    return "bag is full";
}

std::vector<const GearInstance*> Inventory::equipped() const
{
    std::vector<const GearInstance*> out;
    for (const auto& e : m_equip)
        if (const auto* g = std::get_if<GearInstance>(&e); g && !g->broken()) out.push_back(g);
    return out;
}

const GearInstance* Inventory::gearAt(int ref) const { return valid(ref) ? std::get_if<GearInstance>(&at(ref)) : nullptr; }
GearInstance* Inventory::gearAt(int ref) { return valid(ref) ? std::get_if<GearInstance>(&at(ref)) : nullptr; }

std::vector<int> Inventory::takeDirty()
{
    std::vector<int> out(m_dirty.begin(), m_dirty.end());
    m_dirty.clear();
    return out;
}

void Inventory::markAllDirty()
{
    for (int i = 0; i < kInventorySlots; ++i) m_dirty.insert(i);
    for (int i = 0; i < kEquipSlots; ++i) m_dirty.insert(kEquipBase + i);
}

u32 itemValue(const ItemDatabase& db, const SlotContent& c)
{
    if (const auto* st = std::get_if<ItemStack>(&c)) return db.valueOf(st->item, st->variant);
    if (const auto* g = std::get_if<GearInstance>(&c))
    {
        u32 v = 10;
        for (const auto& p : g->parts) v += db.valueOf(p.part, p.material);
        v += static_cast<u32>(std::max(0, g->upgrade)) * 25u;
        v += static_cast<u32>(g->affixes.size()) * 40u;
        return v;
    }
    return 0;
}

SlotContent vendorGoods(const VendorEntry& e, u64 uid)
{
    if (e.gear.empty()) return ItemStack{e.item, e.variant, e.count};
    GearInstance g;
    g.uid = uid;
    g.gear = e.gear;
    for (const auto& p : e.parts) g.parts.push_back({p.slot, p.part, p.material});
    return g;
}

std::vector<std::string> gearProblems(const ItemDatabase& db, const GearInstance& g)
{
    std::vector<std::string> out;
    auto err = [&](std::string e)
    { out.push_back(std::move(e)); };
    const GearDef* gd = db.gear(g.gear);
    if (!gd) return {"unknown gear '" + g.gear + "'"};
    const std::string what = g.gear + ": ";
    for (const auto& p : g.parts)
    {
        const auto slot = std::find_if(gd->parts.begin(), gd->parts.end(), [&](const GearPartSlot& s)
        { return s.name == p.slot; });
        const PartDef* part = db.part(p.part);
        const MaterialDef* mat = db.material(p.material);
        if (slot == gd->parts.end()) err(what + "it has no part slot '" + p.slot + "'");
        else if (!part) err(what + "unknown part '" + p.part + "'");
        else if (std::find(slot->accepts.begin(), slot->accepts.end(), p.part) == slot->accepts.end())
            err(what + "the " + p.slot + " slot doesn't take '" + p.part + "'");
        else if (!mat) err(what + "unknown material '" + p.material + "'");
        else if (!part->accepts(mat->category)) err(what + part->name + " can't be made of " + mat->name);
    }
    for (const auto& s : gd->parts)
        if (!s.optional && std::none_of(g.parts.begin(), g.parts.end(), [&](const GearPartInstance& p)
        { return p.slot == s.name; }))
            err(what + "needs a " + s.name);
    if (g.affixes.size() > static_cast<size_t>(kMaxAffixes)) err(what + "at most " + std::to_string(kMaxAffixes) + " affixes");
    for (size_t i = 0; i < g.affixes.size(); ++i)
    {
        const AffixDef* a = db.affix(g.affixes[i]);
        if (!a) err(what + "unknown affix '" + g.affixes[i] + "'");
        else if (!a->slots.empty() && std::find(a->slots.begin(), a->slots.end(), gd->slot) == a->slots.end())
            err(what + "'" + a->id + "' doesn't go on that slot");
        else if (std::find(g.affixes.begin(), g.affixes.begin() + static_cast<std::ptrdiff_t>(i), g.affixes[i]) != g.affixes.begin() + static_cast<std::ptrdiff_t>(i))
            err(what + "'" + a->id + "' twice");
    }
    if (g.upgrade < 0 || g.upgrade > kMaxUpgrade) err(what + "upgrade 0.." + std::to_string(kMaxUpgrade));
    return out;
}

u32 repairCost(const ItemDatabase& db, const GearInstance& g, double rate)
{
    const int lost = std::clamp(kMaxDurability - g.durability, 0, kMaxDurability);
    if (lost == 0) return 0;
    const double cost = itemValue(db, g) * (static_cast<double>(lost) / kMaxDurability) * rate;
    return std::max<u32>(1, static_cast<u32>(std::ceil(cost)));
}

std::string gearName(const GearInstance& g, const ItemDatabase& db)
{
    const GearDef* gd = db.gear(g.gear);
    std::string name = gd ? gd->name : g.gear;
    if (!g.parts.empty())
        if (const MaterialDef* m = db.material(g.parts.front().material)) name = m->name + " " + name;
    for (const auto& a : g.affixes)
        if (const AffixDef* ad = db.affix(a)) name = ad->name.starts_with("of ") ? name + " " + ad->name : ad->name + " " + name; // "of Fortitude" goes after
    if (g.upgrade > 0) name += " +" + std::to_string(g.upgrade);
    return name;
}

std::string tradeCategory(const ItemDatabase& db, const SlotContent& c)
{
    if (std::holds_alternative<GearInstance>(c)) return "gear";
    const auto* st = std::get_if<ItemStack>(&c);
    if (!st) return {};
    if (!st->variant.empty()) return "part";
    const StackItemDef* d = db.item(st->item);
    if (!d) return {};
    return nameOf(d->category);
}

std::vector<std::string> tradeKinds(const ItemDatabase& db, const SlotContent& c)
{
    std::vector<std::string> kinds;
    const std::string cat = tradeCategory(db, c);
    if (cat.empty()) return kinds;
    kinds.push_back(cat);
    auto add = [&](std::string k)
    {
        if (!k.empty() && std::find(kinds.begin(), kinds.end(), k) == kinds.end()) kinds.push_back(std::move(k));
    };
    if (const auto* g = std::get_if<GearInstance>(&c))
    {
        if (const GearDef* gd = db.gear(g->gear))
        {
            switch (gd->slot)
            {
                case EquipSlot::Weapon: add(gd->tool.empty() ? "weapon" : "tool"); break;
                case EquipSlot::Offhand: add(gd->weapon == "shield" ? "armour" : "weapon"); break;
                case EquipSlot::Helm:
                case EquipSlot::Chest:
                case EquipSlot::Legs:
                case EquipSlot::Boots: add("armour"); break;
                case EquipSlot::Ring:
                case EquipSlot::Amulet: add("jewellery"); break;
                case EquipSlot::None: break;
            }
        }
        if (!g->affixes.empty()) add("affixed"); // Stage 13 milestone 4: the Artificer's goods
        // The material category most of it is made of (by part cost; the first part wins a tie).
        std::vector<std::pair<MaterialCategory, i32>> units;
        for (const auto& p : g->parts)
        {
            const MaterialDef* m = db.material(p.material);
            const PartDef* pd = db.part(p.part);
            if (!m) continue;
            auto it = std::find_if(units.begin(), units.end(), [&](const auto& u)
            { return u.first == m->category; });
            if (it == units.end()) units.emplace_back(m->category, 0), it = units.end() - 1;
            it->second += pd ? std::max(1, pd->cost) : 1;
        }
        const auto most = std::max_element(units.begin(), units.end(), [](const auto& a, const auto& b)
        { return a.second < b.second; });
        if (most != units.end()) add(nameOf(most->first));
        return kinds;
    }
    const auto& st = std::get<ItemStack>(c);
    if (!st.variant.empty())
    { // a part: its material
        if (const MaterialDef* m = db.material(st.variant)) add(nameOf(m->category));
        return kinds;
    }
    if (const MaterialDef* m = db.materialForItem(st.item)) add(nameOf(m->category));
    if (const StackItemDef* d = db.item(st.item))
        for (const auto& t : d->tags) add(t);
    return kinds;
}

i32 tradeTier(const ItemDatabase& db, const SlotContent& c)
{
    if (const auto* g = std::get_if<GearInstance>(&c))
    {
        i32 tier = 0;
        for (const auto& p : g->parts)
            if (const MaterialDef* m = db.material(p.material)) tier = std::max(tier, m->tier);
        return tier;
    }
    if (const auto* st = std::get_if<ItemStack>(&c))
    {
        if (!st->variant.empty())
            if (const MaterialDef* m = db.material(st->variant)) return m->tier;
        if (const MaterialDef* m = db.materialForItem(st->item)) return m->tier;
    }
    return 0;
}

std::optional<double> merchantRate(const ItemDatabase& db, const SlotContent& c, const std::vector<std::string>& buys, double sellRate,
    const std::vector<std::string>& prefers, double preferRate)
{
    const auto kinds = tradeKinds(db, c);
    if (kinds.empty()) return std::nullopt;
    for (const auto& k : kinds)
        if (std::find(prefers.begin(), prefers.end(), k) != prefers.end()) return preferRate;
    if (std::find(buys.begin(), buys.end(), kinds.front()) != buys.end()) return sellRate;
    return std::nullopt;
}

const VendorDef* bestMerchantFor(const ItemDatabase& db, const SlotContent& c, double* rate)
{
    const VendorDef* best = nullptr;
    double bestRate = 0.0;
    for (const auto& v : db.vendors())
    {
        if (v.bank) continue;
        const auto r = vendorPays(db, c, v);
        if (r && *r > bestRate)
        {
            best = &v;
            bestRate = *r;
        }
    }
    if (rate) *rate = bestRate;
    return best;
}

u32 sellPriceEach(const ItemDatabase& db, const SlotContent& c, double rate)
{
    const u32 unit = itemValue(db, c);
    return unit == 0 ? 0 : std::max<u32>(1, static_cast<u32>(std::floor(unit * rate)));
}

double bulkSellRate(double rate, double fullRate, u32 count, u32 maxStack)
{
    if (fullRate <= rate || maxStack == 0) return rate;
    const double full = std::min(1.0, static_cast<double>(count) / static_cast<double>(maxStack));
    return rate + (fullRate - rate) * full;
}

double bulkDiscount(u32 units, u32 per, double step, double most)
{
    if (per == 0 || units < per) return 0.0;
    return std::clamp(step * static_cast<double>(units / per - 1), 0.0, most);
}

std::optional<double> vendorPays(const ItemDatabase& db, const SlotContent& c, const VendorDef& v)
{
    auto r = merchantRate(db, c, v.buys, v.sellRate, v.prefers, v.preferRate);
    if (r && v.bulk)
        if (const auto* st = std::get_if<ItemStack>(&c)) *r = bulkSellRate(*r, v.bulk->sellRate, st->count, db.maxStack(st->item));
    return r;
}

} // namespace bq
