#include "bq/items/GearRoller.h"

#include <algorithm>

namespace bq
{

namespace
{

struct FocusInfo
{
    const char* id;
    const char* label;
    const char* stats; // for the window
    std::vector<std::string_view> members;
};

const std::array<FocusInfo, kGearFocusCount>& focusTable()
{
    static const std::array<FocusInfo, kGearFocusCount> t = {{
        {"might", "Might", "damage, attack speed, critical hits", {"damage", "attack_speed", "crit_chance"}},
        {"guard", "Guard", "armour, health, blocking, ward, DoT resist", {"armor", "max_health", "block_power", "ward", "dot_resist"}},
        {"arcane", "Arcane", "spell power, mana, healing", {"spell_power", "max_mana", "mana_regen", "healing_power"}},
        {"swift", "Swift", "speed, stamina, jumping, climbing", {"move_speed", "jump_power", "max_stamina", "stamina_regen", "sprint_cost", "climb_cost"}},
        {"craft", "Craft", "gathering, light", {"gather_speed", "light_radius"}},
    }};
    return t;
}

// splitmix64: a small, well-mixed generator; the roll must not depend on the platform's std engines.
struct Rng
{
    u64 s;
    u64 next()
    {
        u64 z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    size_t below(size_t n) { return n ? static_cast<size_t>(next() % n) : 0; }
    bool coin() { return (next() & 1) != 0; }
};

bool touches(const StatMap& s, const std::vector<GearFocus>& focus)
{
    for (const auto& [k, v] : s)
        if (v != 0.0)
            if (const auto f = focusOfStat(k); f && std::find(focus.begin(), focus.end(), *f) != focus.end()) return true;
    return false;
}

bool touches(const PartDef& p, const std::vector<GearFocus>& focus) { return touches(p.stats, focus); }

// Materials a part can be made of under the tier cap (never relics), highest tier first. A part
// nothing under the cap makes (a gem setting at level 1) takes the lowest tier that does.
std::vector<const MaterialDef*> materialsFor(const ItemDatabase& db, const PartDef& p, int cap)
{
    std::vector<const MaterialDef*> out;
    int lowest = 1000;
    for (const auto& m : db.materials())
        if (m.category != MaterialCategory::Relic && p.accepts(m.category)) lowest = std::min(lowest, m.tier);
    cap = std::max(cap, lowest);
    for (const auto& m : db.materials())
        if (m.category != MaterialCategory::Relic && m.tier <= cap && p.accepts(m.category)) out.push_back(&m);
    std::sort(out.begin(), out.end(), [](const MaterialDef* a, const MaterialDef* b)
    { return a->tier != b->tier ? a->tier > b->tier : a->id < b->id; });
    return out;
}

// The parts of a part slot that can be made at this cap.
std::vector<const PartDef*> partsFor(const ItemDatabase& db, const GearPartSlot& s, int cap)
{
    std::vector<const PartDef*> out;
    for (const auto& id : s.accepts)
        if (const PartDef* p = db.part(id); p && !materialsFor(db, *p, cap).empty()) out.push_back(p);
    return out;
}

template <class T, class Pred>
std::vector<T> preferred(const std::vector<T>& all, Pred&& good)
{
    std::vector<T> hit;
    for (const T& x : all)
        if (good(x)) hit.push_back(x);
    return hit.empty() ? all : hit;
}

} // namespace

const char* nameOf(GearFocus f) { return focusTable()[static_cast<size_t>(f)].id; }
const char* labelOf(GearFocus f) { return focusTable()[static_cast<size_t>(f)].label; }
const char* statsOf(GearFocus f) { return focusTable()[static_cast<size_t>(f)].stats; }

std::optional<GearFocus> gearFocusFromString(std::string_view s)
{
    for (size_t i = 0; i < kGearFocusCount; ++i)
        if (s == focusTable()[i].id) return static_cast<GearFocus>(i);
    return std::nullopt;
}

std::optional<GearFocus> focusOfStat(std::string_view stat)
{
    for (size_t i = 0; i < kGearFocusCount; ++i)
        for (const auto m : focusTable()[i].members)
            if (m == stat) return static_cast<GearFocus>(i);
    return std::nullopt;
}

int rollTierCap(int level) { return std::clamp(1 + level / 5, 1, 5); }

bool affixTouches(const AffixDef& a, GearFocus f)
{
    if (!a.focus.empty()) return std::find(a.focus.begin(), a.focus.end(), nameOf(f)) != a.focus.end();
    const std::vector<GearFocus> one{f};
    return touches(a.flat, one) || touches(a.percent, one);
}

std::optional<GearInstance> rollGear(const ItemDatabase& db, const GearRoll& roll, std::string* error)
{
    auto fail = [&](std::string e) -> std::optional<GearInstance>
    {
        if (error) *error = std::move(e);
        return std::nullopt;
    };
    if (roll.focus.empty() || roll.focus.size() > 2 || (roll.focus.size() == 2 && roll.focus[0] == roll.focus[1])) return fail("Pick one or two different focuses");
    if (!roll.set.empty())
    { // Stage 14: a set piece
        const SetDef* s = db.set(roll.set);
        const AffixDef* a = s ? db.affix(s->affix) : nullptr;
        if (!a) return fail("Unknown set");
        if (std::find(a->slots.begin(), a->slots.end(), roll.slot) == a->slots.end()) return fail("The " + s->name + " set has no piece for that slot");
    }
    const int level = std::clamp(roll.level, 1, 100);
    const int cap = rollTierCap(level);
    Rng rng{roll.seed ^ (static_cast<u64>(roll.slot) << 56) ^ (static_cast<u64>(level) << 40)};
    const auto& focus = roll.focus;

    // A template for the slot whose required parts can all be made.
    std::vector<const GearDef*> templates;
    for (const auto& g : db.gearTemplates())
    {
        if (g.slot != roll.slot || g.tool == "pick") continue;
        const bool makeable = std::all_of(g.parts.begin(), g.parts.end(), [&](const GearPartSlot& s)
        { return s.optional || !partsFor(db, s, cap).empty(); });
        if (makeable && !g.parts.empty()) templates.push_back(&g);
    }
    if (templates.empty()) return fail("Nothing can be made for that slot");
    std::sort(templates.begin(), templates.end(), [](const GearDef* a, const GearDef* b)
    { return a->id < b->id; });
    // (By its parts: every weapon's base attack_speed is a rate, not a leaning.)
    templates = preferred(templates, [&](const GearDef* g)
    {
        for (const auto& s : g->parts)
            for (const PartDef* p : partsFor(db, s, cap))
                if (touches(*p, focus)) return true;
        return false;
    });
    const GearDef& gd = *templates[rng.below(templates.size())];

    GearInstance g;
    g.gear = gd.id;
    for (const auto& s : gd.parts)
    {
        auto parts = partsFor(db, s, cap);
        if (parts.empty()) continue; // an optional slot nothing can fill
        const auto fits = preferred(parts, [&](const PartDef* p)
        { return touches(*p, focus); });
        const PartDef& part = *fits[rng.below(fits.size())];
        if (s.optional && !touches(part, focus) && !rng.coin()) continue;
        // A material from the top two tiers under the cap (the best there is if none), preferring
        // one whose bonus touches the focus.
        const auto mats = materialsFor(db, part, cap);
        std::vector<const MaterialDef*> window;
        for (const MaterialDef* m : mats)
            if (m->tier >= cap - 1) window.push_back(m);
        if (window.empty())
            for (const MaterialDef* m : mats)
                if (m->tier == mats.front()->tier) window.push_back(m);
        window = preferred(window, [&](const MaterialDef* m)
        { return touches(m->bonus, focus); });
        g.parts.push_back({s.name, part.id, window[rng.below(window.size())]->id});
    }
    g.upgrade = static_cast<i32>(rng.below(static_cast<size_t>(std::min(kMaxUpgrade, level / 6)) + 1));

    // Affixes allowed in the slot, those touching the focus first, no two alike.
    std::vector<const AffixDef*> onFocus, others;
    if (!roll.set.empty()) g.affixes.push_back(db.set(roll.set)->affix); // checked above
    if (!roll.affix.empty() && std::find(g.affixes.begin(), g.affixes.end(), roll.affix) == g.affixes.end()) g.affixes.push_back(roll.affix); // Stage 15: a rare's unique
    for (const auto& a : db.affixes())
    {
        if (db.setOfAffix(a.id)) continue; // Stage 14: set affixes come only with their set
        if (a.heroic || a.unique) continue; // Stage 15: Heroic and unique affixes come only from their runes and rares
        if (!a.slots.empty() && std::find(a.slots.begin(), a.slots.end(), roll.slot) == a.slots.end()) continue;
        const bool hit = std::any_of(focus.begin(), focus.end(), [&](GearFocus f)
        { return affixTouches(a, f); });
        (hit ? onFocus : others).push_back(&a);
    }
    const size_t want = std::min<size_t>(kMaxAffixes, level >= 10 ? 2 : 1);
    while (g.affixes.size() < want && !(onFocus.empty() && others.empty()))
    {
        auto& pool = onFocus.empty() ? others : onFocus;
        const size_t i = rng.below(pool.size());
        g.affixes.push_back(pool[i]->id);
        pool.erase(pool.begin() + static_cast<std::ptrdiff_t>(i));
    }
    return g;
}

} // namespace bq
