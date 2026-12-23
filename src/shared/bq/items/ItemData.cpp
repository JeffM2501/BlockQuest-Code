#include "bq/items/ItemData.h"

#include "bq/core/Hash.h"
#include "bq/items/GearRoller.h"
#include "bq/vfs/Vfs.h"
#include "bq/world/BlockRegistry.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <set>

namespace bq
{

using nlohmann::json;

std::optional<MaterialCategory> materialCategoryFromString(std::string_view s)
{
    if (s == "metal") return MaterialCategory::Metal;
    if (s == "wood") return MaterialCategory::Wood;
    if (s == "hide") return MaterialCategory::Hide;
    if (s == "cloth") return MaterialCategory::Cloth;
    if (s == "gem") return MaterialCategory::Gem;
    if (s == "relic") return MaterialCategory::Relic;
    return std::nullopt;
}

const char* nameOf(MaterialCategory c)
{
    switch (c)
    {
        case MaterialCategory::Metal: return "metal";
        case MaterialCategory::Wood: return "wood";
        case MaterialCategory::Hide: return "hide";
        case MaterialCategory::Cloth: return "cloth";
        case MaterialCategory::Gem: return "gem";
        case MaterialCategory::Relic: return "relic";
    }
    return "?";
}

const char* nameOf(ItemCategory c)
{
    switch (c)
    {
        case ItemCategory::Material: return "material";
        case ItemCategory::Refined: return "refined";
        case ItemCategory::Rune: return "rune";
        case ItemCategory::Prop: return "prop";
        case ItemCategory::Misc: return "misc";
        case ItemCategory::Consumable: return "consumable";
        case ItemCategory::Mount: return "mount";
    }
    return "?";
}

u32 itemCooldownHash(std::string_view group) { return ItemDatabase::hashId("item:" + std::string(group)); }

std::string stationPhrase(std::string_view block)
{
    std::string name(block);
    std::replace(name.begin(), name.end(), '_', ' ');
    if (name.empty()) return "a station";
    const bool vowel = std::string_view("aeiou").find(static_cast<char>(std::tolower(static_cast<unsigned char>(name[0])))) != std::string_view::npos;
    return (vowel ? "an " : "a ") + name;
}

bool PartDef::accepts(MaterialCategory c) const { return std::find(categories.begin(), categories.end(), c) != categories.end(); }

const std::string& PartDef::resolveModel(std::string_view speciesId, std::string_view bodyTypeId,
    std::span<const std::string> fitKeys, std::span<const std::string> tags) const
{
    if (!models.empty())
    {
        if (!speciesId.empty() && !bodyTypeId.empty())
        {
            std::string qualified;
            qualified.reserve(speciesId.size() + 1 + bodyTypeId.size());
            qualified.append(speciesId);
            qualified.push_back(':');
            qualified.append(bodyTypeId);
            if (auto it = models.find(qualified); it != models.end() && !it->second.empty()) return it->second;
        }
        if (!bodyTypeId.empty())
            if (auto it = models.find(std::string(bodyTypeId)); it != models.end() && !it->second.empty()) return it->second;
        for (const auto& fk : fitKeys)
            if (auto it = models.find(fk); it != models.end() && !it->second.empty()) return it->second;
        for (const auto& tag : tags)
            if (auto it = models.find(tag); it != models.end() && !it->second.empty()) return it->second;
    }
    return model;
}

u32 ItemDatabase::hashId(std::string_view id) { return static_cast<u32>(fnv1a64(id) & 0xFFFFFFFFu); }

namespace
{

StatMap stats(const json& j, const char* key)
{
    StatMap out;
    if (j.contains(key) && j[key].is_object())
        for (const auto& [k, v] : j[key].items())
            if (v.is_number()) out[k] = v.get<double>();
    return out;
}

glm::vec3 vec3(const json& j, const char* key, glm::vec3 def)
{
    if (!j.contains(key) || !j[key].is_array() || j[key].size() != 3) return def;
    return {j[key][0].get<float>(), j[key][1].get<float>(), j[key][2].get<float>()};
}

u32 color(const json& j, const char* key, u32 def)
{
    if (!j.contains(key)) return def;
    if (j[key].is_string()) return parseColor(j[key].get<std::string>()).value_or(def);
    return j[key].get<u32>();
}

std::optional<ItemCategory> itemCategory(std::string_view s)
{
    if (s == "material") return ItemCategory::Material;
    if (s == "refined") return ItemCategory::Refined;
    if (s == "rune") return ItemCategory::Rune;
    if (s == "prop") return ItemCategory::Prop;
    if (s == "misc") return ItemCategory::Misc;
    if (s == "consumable") return ItemCategory::Consumable;
    if (s == "mount") return ItemCategory::Mount;
    return std::nullopt;
}

std::vector<std::string> strings(const json& j, const char* key)
{
    std::vector<std::string> out;
    if (j.contains(key) && j[key].is_array())
        for (const auto& s : j[key]) out.push_back(s.get<std::string>());
    return out;
}

// The `consumable` block of a consumable item. "" or the first thing wrong with it.
std::string parseConsumable(const json& c, const std::string& itemId, ConsumableDef& d)
{
    if (!c.is_object()) return "consumable must be an object";
    d.cooldownGroup = c.value("cooldown_group", itemId);
    d.cooldown = c.value("cooldown", 0.0);
    d.castTime = c.value("cast_time", 0.0);
    const std::string when = c.value("use", std::string("any"));
    if (when == "any") d.when = ConsumableDef::When::Any;
    else if (when == "combat") d.when = ConsumableDef::When::Combat;
    else if (when == "out_of_combat") d.when = ConsumableDef::When::OutOfCombat;
    else return "use must be any, combat or out_of_combat";
    d.heal = c.value("heal", 0.0);
    d.mana = c.value("mana", 0.0);
    d.stamina = c.value("stamina", 0.0);
    d.applyStatus = strings(c, "apply_status");
    d.clearStatus = strings(c, "clear_status");
    if (d.cooldown < 0.0 || d.castTime < 0.0 || d.heal < 0.0 || d.mana < 0.0 || d.stamina < 0.0)
        return "cooldown, cast_time, heal, mana and stamina can't be negative";
    if (d.heal + d.mana + d.stamina <= 0.0 && d.applyStatus.empty() && d.clearStatus.empty())
        return "does nothing (give it heal, mana, stamina, apply_status or clear_status)";
    return {};
}

std::vector<ItemAmount> amounts(const json& j, const char* key)
{
    std::vector<ItemAmount> out;
    if (j.contains(key) && j[key].is_array())
        for (const auto& a : j[key]) out.push_back({a.at("item").get<std::string>(), a.value("count", 1u)});
    return out;
}

} // namespace

void ItemDatabase::parse(std::string_view text, const std::string& src, std::vector<std::string>& errors)
{
    auto j = json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object())
    {
        errors.push_back(src + ": invalid JSON");
        return;
    }
    auto err = [&](const std::string& what)
    { errors.push_back(src + ": " + what); };
    try
    {
        for (const auto& m : j.value("materials", json::array()))
        {
            MaterialDef d;
            d.id = m.at("id").get<std::string>();
            d.name = m.value("name", d.id);
            auto cat = materialCategoryFromString(m.value("category", std::string()));
            if (!cat)
            {
                err("material " + d.id + ": unknown category '" + m.value("category", std::string()) + "' (metal, wood, hide, cloth, gem or relic)");
                continue;
            }
            d.category = *cat;
            d.tier = m.value("tier", 1);
            d.multiplier = m.value("multiplier", 1.0);
            d.color = color(m, "color", d.color);
            d.bonus = stats(m, "bonus");
            d.item = m.value("item", std::string());
            if (d.tier < 1 || d.tier > 5 || d.multiplier <= 0.0)
            {
                err("material " + d.id + ": tier 1..5 and multiplier > 0 required");
                continue;
            }
            m_materials.push_back(std::move(d));
        }
        for (const auto& p : j.value("parts", json::array()))
        {
            PartDef d;
            d.id = p.at("id").get<std::string>();
            d.name = p.value("name", d.id);
            d.icon = p.value("icon", std::string());
            bool ok = true;
            for (const auto& c : p.value("categories", json::array()))
            {
                auto cat = materialCategoryFromString(c.get<std::string>());
                if (!cat)
                {
                    err("part " + d.id + ": unknown material category " + c.get<std::string>());
                    ok = false;
                    break;
                }
                d.categories.push_back(*cat);
            }
            if (!ok) continue;
            if (d.categories.empty())
            {
                err("part " + d.id + ": needs at least one material category");
                continue;
            }
            d.cost = p.value("cost", 1);
            if (d.cost < 1)
            {
                err("part " + d.id + ": cost must be >= 1");
                continue;
            }
            d.stats = stats(p, "stats");
            for (const auto& v : p.value("visuals", json::array()))
            {
                VisualBox b;
                b.attach = v.value("attach", b.attach);
                b.offset = vec3(v, "offset", b.offset);
                b.size = vec3(v, "size", b.size);
                b.shade = v.value("shade", 1.0);
                d.visuals.push_back(b);
            }
            d.model = p.value("model", std::string());
            if (auto mit = p.find("models"); mit != p.end() && mit->is_object())
            {
                for (auto& [mk, mv] : mit->items())
                    if (mv.is_string() && !mv.get_ref<const std::string&>().empty())
                        d.models[mk] = mv.get<std::string>();
            }
            d.socket = p.value("socket", d.visuals.empty() ? std::string("hand_r") : d.visuals.front().attach);
            m_parts.push_back(std::move(d));
        }
        for (const auto& g : j.value("gear", json::array()))
        {
            GearDef d;
            d.id = g.at("id").get<std::string>();
            d.name = g.value("name", d.id);
            auto slot = equipSlotFromString(g.value("slot", std::string("none")));
            if (!slot || *slot == EquipSlot::None)
            {
                err("gear " + d.id + ": needs an equipment slot");
                continue;
            }
            d.slot = *slot;
            for (const auto& s : g.value("parts", json::array()))
            {
                GearPartSlot ps;
                ps.name = s.at("name").get<std::string>();
                for (const auto& a : s.value("accepts", json::array())) ps.accepts.push_back(a.get<std::string>());
                ps.optional = s.value("optional", false);
                d.parts.push_back(std::move(ps));
            }
            if (d.parts.empty())
            {
                err("gear " + d.id + ": needs at least one part slot");
                continue;
            }
            d.stats = stats(g, "stats");
            d.tool = g.value("tool", std::string());
            d.weapon = g.value("weapon", std::string());
            if (d.weapon.empty() && d.slot == EquipSlot::Weapon) d.weapon = "melee";
            if (!d.weapon.empty() && d.weapon != "melee" && d.weapon != "bow" && d.weapon != "staff" && d.weapon != "shield" && d.weapon != "dagger")
                err("gear " + d.id + ": weapon must be melee, dagger, bow, staff or shield");
            d.script = g.value("script", std::string());
            d.icon = g.value("icon", std::string());
            m_gear.push_back(std::move(d));
        }
        for (const auto& i : j.value("items", json::array()))
        {
            StackItemDef d;
            d.id = i.at("id").get<std::string>();
            d.name = i.value("name", d.id);
            auto cat = itemCategory(i.value("category", std::string("misc")));
            if (!cat)
            {
                err("item " + d.id + ": unknown category");
                continue;
            }
            d.category = *cat;
            d.maxStack = i.value("max_stack", 64u);
            d.color = color(i, "color", d.color);
            d.affix = i.value("affix", std::string());
            d.placeBlock = i.value("place_block", std::string());
            d.icon = i.value("icon", std::string());
            d.teaches = i.value("teaches", std::string());
            for (const auto& t : i.value("tags", json::array())) d.tags.push_back(t.get<std::string>());
            static constexpr u32 kDefaultValue[] = {2, 8, 60, 20, 4, 10, 200}; // material, refined, rune, prop, misc, consumable, mount
            d.value = i.value("value", kDefaultValue[static_cast<int>(d.category)]);
            if (d.category == ItemCategory::Consumable)
            {
                ConsumableDef c;
                const std::string why = i.contains("consumable") ? parseConsumable(i["consumable"], d.id, c) : "needs a consumable block";
                if (!why.empty())
                {
                    err("item " + d.id + ": " + why);
                    continue;
                }
                d.consumable = std::move(c);
                if (i.contains("variants"))
                {
                    if (!i["variants"].is_object())
                    {
                        err("item " + d.id + ": variants must be an object");
                        continue;
                    }
                    bool bad = false;
                    for (const auto& [vid, vj] : i["variants"].items())
                    {
                        ItemVariant v;
                        v.id = vid;
                        v.name = vj.value("name", vid);
                        v.heal = vj.value("heal", 0.0);
                        v.mana = vj.value("mana", 0.0);
                        v.stamina = vj.value("stamina", 0.0);
                        v.applyStatus = strings(vj, "apply_status");
                        if (vid.empty() || vid.find('+') != std::string::npos || vid.size() > 24 || v.heal < 0.0 || v.mana < 0.0 || v.stamina < 0.0)
                        {
                            err("item " + d.id + ": variant '" + vid + "': ids are 1..24 characters without '+', bonuses can't be negative");
                            bad = true;
                            break;
                        }
                        d.variants.push_back(std::move(v));
                    }
                    if (bad) continue;
                }
            }
            else if (d.category == ItemCategory::Mount) // Stage 15: a Bridle
            {
                const json& mj = i.contains("mount") ? i["mount"] : json();
                MountItemDef m;
                m.status = mj.is_object() ? mj.value("status", std::string()) : std::string();
                m.level = mj.is_object() ? mj.value("level", 1) : 1;
                m.castTime = mj.is_object() ? mj.value("cast_time", m.castTime) : m.castTime;
                if (m.status.empty() || m.level < 1 || m.level > 100 || m.castTime < 0.0 || i.contains("consumable") || i.contains("variants"))
                {
                    err("item " + d.id + ": a mount needs a mount block with its status, level 1..100 and cast_time >= 0 (and no consumable block)");
                    continue;
                }
                d.mount = std::move(m);
                d.maxStack = i.value("max_stack", 1u);
            }
            else if (i.contains("mount"))
            {
                err("item " + d.id + ": a mount block needs \"category\": \"mount\"");
                continue;
            }
            else if (i.contains("variants"))
            {
                err("item " + d.id + ": only consumables have variants");
                continue;
            }
            else if (i.contains("consumable"))
            {
                err("item " + d.id + ": a consumable block needs \"category\": \"consumable\"");
                continue;
            }
            if (d.maxStack < 1 || d.maxStack > 999)
            {
                err("item " + d.id + ": max_stack 1..999");
                continue;
            }
            m_items.push_back(std::move(d));
        }
        for (const auto& a : j.value("affixes", json::array()))
        {
            AffixDef d;
            d.id = a.at("id").get<std::string>();
            d.name = a.value("name", d.id);
            d.flat = stats(a, "flat");
            d.percent = stats(a, "percent");
            if (a.contains("glow")) d.glow = color(a, "glow", 0xFFFFFFFF);
            d.script = a.value("script", std::string());
            for (const auto& f : a.value("focus", json::array())) d.focus.push_back(f.get<std::string>());
            d.heroic = a.value("heroic", false);
            d.unique = a.value("unique", false);
            for (const auto& s : a.value("slots", json::array()))
            {
                auto slot = equipSlotFromString(s.get<std::string>());
                if (slot) d.slots.push_back(*slot);
            }
            m_affixes.push_back(std::move(d));
        }
        // Stage 14 milestone 9: gear sets, "bonuses": {"2": {flat, percent, script}, "4": {...}}.
        for (const auto& s : j.value("sets", json::array()))
        {
            SetDef d;
            d.id = s.at("id").get<std::string>();
            d.name = s.value("name", d.id);
            d.affix = s.value("affix", std::string());
            d.seal = s.value("seal", std::string());
            d.level = s.value("level", d.level);
            if (s.contains("bonuses") && !s["bonuses"].is_object())
            {
                err("set " + d.id + ": bonuses must be an object of piece counts (\"2\": {...})");
                continue;
            }
            bool ok = true;
            const json bonuses = s.value("bonuses", json::object());
            for (const auto& [k, b] : bonuses.items())
            {
                SetBonus bonus;
                try
                {
                    bonus.pieces = std::stoi(k);
                }
                catch (const std::exception&)
                {
                    bonus.pieces = 0;
                }
                if (bonus.pieces < 1 || bonus.pieces > kEquipSlots || std::to_string(bonus.pieces) != k || !b.is_object())
                {
                    err("set " + d.id + ": bonus '" + k + "' must be a piece count 1.." + std::to_string(kEquipSlots) + " with an object");
                    ok = false;
                    break;
                }
                bonus.flat = stats(b, "flat");
                bonus.percent = stats(b, "percent");
                bonus.script = b.value("script", std::string());
                d.bonuses.push_back(std::move(bonus));
            }
            if (!ok) continue;
            std::sort(d.bonuses.begin(), d.bonuses.end(), [](const SetBonus& a, const SetBonus& b)
            { return a.pieces < b.pieces; });
            m_sets.push_back(std::move(d));
        }
        for (const auto& r : j.value("recipes", json::array()))
        {
            RecipeDef d;
            d.id = r.at("id").get<std::string>();
            d.name = r.value("name", d.id);
            d.station = r.value("station", std::string());
            d.inputs = amounts(r, "inputs");
            d.outputs = amounts(r, "outputs");
            d.skill = r.value("skill", std::string());
            d.xp = r.value("xp", 0u);
            d.minLevel = r.value("min_level", 1);
            d.basic = r.value("basic", true);
            for (const auto& a : r.value("add_ins", json::array()))
                d.addIns.push_back({a.at("item").get<std::string>(), a.value("count", 1u), a.value("variant", std::string())});
            d.addInSlots = r.value("add_in_slots", d.addIns.empty() ? 0 : 1);
            if (d.addInSlots < 0 || d.addInSlots > 3 || d.addInSlots > static_cast<int>(d.addIns.size()))
            {
                err("recipe " + d.id + ": add_in_slots must be 0..3 and at most the number of add_ins");
                continue;
            }
            if (d.xp > 100000)
            {
                err("recipe " + d.id + ": xp must be at most 100000");
                continue;
            }
            if (d.minLevel < 1 || d.minLevel > 99)
            {
                err("recipe " + d.id + ": min_level must be 1..99");
                continue;
            }
            if (d.inputs.empty() || d.outputs.empty())
            {
                err("recipe " + d.id + ": needs inputs and outputs");
                continue;
            }
            m_recipes.push_back(std::move(d));
        }
        for (const auto& t : j.value("loot_tables", json::array()))
        {
            LootTable d;
            d.id = t.at("id").get<std::string>();
            d.rollsMin = t.value("rolls_min", 1u);
            d.rollsMax = t.value("rolls_max", d.rollsMin);
            if (t.contains("gold"))
            {
                const auto& g = t.at("gold");
                if (!g.is_array() || g.size() != 2)
                {
                    err("loot table " + d.id + ": gold must be [min, max]");
                    continue;
                }
                d.goldMin = g[0].get<u32>();
                d.goldMax = g[1].get<u32>();
            }
            for (const auto& e : t.value("entries", json::array()))
            {
                LootEntry le;
                le.item = e.at("item").get<std::string>();
                le.variant = e.value("variant", std::string());
                le.min = e.value("min", 1u);
                le.max = e.value("max", le.min);
                le.weight = e.value("weight", 1u);
                d.entries.push_back(std::move(le));
            }
            bool bad = (d.entries.empty() && d.goldMax == 0) || d.rollsMax < d.rollsMin || d.rollsMax > 16 || d.goldMax < d.goldMin;
            for (const auto& e : d.entries) bad |= e.max < e.min || e.weight == 0;
            if (bad)
            {
                err("loot table " + d.id + ": needs entries (min <= max, weight > 0) and rolls 0..16");
                continue;
            }
            m_loot.push_back(std::move(d));
        }
        for (const auto& v : j.value("vendors", json::array()))
        {
            VendorDef d;
            d.id = v.at("id").get<std::string>();
            d.name = v.value("name", d.id);
            d.creature = v.value("creature", std::string());
            d.sellRate = v.value("sell_rate", d.sellRate);
            d.bank = v.value("bank", false);
            d.repairs = v.value("repairs", false);
            d.standingPays = v.value("standing_pays", false);
            d.broker = v.value("broker", false);
            d.bazaar = v.value("bazaar", false);
            d.stall = v.value("stall", false);
            d.consign = v.value("consign", false);
            d.markup = v.value("markup", d.markup);
            d.faction = v.value("faction", std::string());
            d.restockSeconds = v.value("restock_seconds", d.restockSeconds);
            for (const auto& c : v.value("buys", json::array())) d.buys.push_back(c.get<std::string>());
            for (const auto& c : v.value("prefers", json::array())) d.prefers.push_back(c.get<std::string>());
            d.preferRate = v.value("prefer_rate", d.prefers.empty() ? 0.0 : d.sellRate);
            if (v.contains("resale"))
            {
                const json r = v["resale"].is_object() ? v["resale"] : json{{"max", 0}};
                VendorDef::Resale rs;
                rs.markup = r.value("markup", rs.markup);
                rs.after = r.value("after", rs.after);
                rs.lasts = r.value("lasts", rs.lasts);
                rs.max = r.value("max", rs.max);
                if (rs.markup < 1.0 || rs.after < 0.0 || rs.lasts <= 0.0 || rs.max == 0 || rs.max > 32)
                {
                    err("vendor " + d.id + ": resale needs markup >= 1, after >= 0, lasts > 0 and max 1..32");
                    continue;
                }
                d.resale = rs;
            }
            if (v.contains("bulk"))
            {
                const json b = v["bulk"].is_object() ? v["bulk"] : json{{"per", 0}};
                VendorDef::Bulk bk;
                bk.sellRate = b.value("sell_rate", d.sellRate);
                bk.per = b.value("per", bk.per);
                bk.step = b.value("step", bk.step);
                bk.most = b.value("most", bk.most);
                if (bk.sellRate < d.sellRate || bk.sellRate > 1.0 || bk.per == 0 || bk.per > 1000 || bk.step < 0.0 || bk.step > 0.5 || bk.most < 0.0 ||
                    bk.most > 0.9)
                {
                    err("vendor " + d.id + ": bulk needs sell_rate from the vendor's sell_rate to 1, per 1..1000, step 0..0.5 and most 0..0.9");
                    continue;
                }
                d.bulk = bk;
            }
            for (const auto& e : v.value("sells", json::array()))
            {
                VendorEntry ve;
                if (e.contains("gear")) // Stage 16
                {
                    ve.gear = e["gear"].get<std::string>();
                    const json parts = e.value("parts", json::object()); // items() of a temporary would dangle
                    for (const auto& [slot, pm] : parts.items())
                    {
                        const std::string made = pm.get<std::string>();
                        const size_t colon = made.find(':');
                        if (colon == std::string::npos) err("vendor " + d.id + ": gear " + ve.gear + ": part " + slot + " must be \"part:material\", not \"" + made + "\"");
                        else ve.parts.push_back({slot, made.substr(0, colon), made.substr(colon + 1)});
                    }
                    if (e.contains("item") || e.contains("variant") || e.contains("count")) err("vendor " + d.id + ": gear " + ve.gear + " takes no item, variant or count");
                }
                else ve.item = e.at("item").get<std::string>();
                ve.variant = e.value("variant", std::string());
                ve.count = e.value("count", 1u);
                ve.price = e.value("price", 0u);
                ve.stock = e.value("stock", -1);
                ve.needsTier = e.value("requires", std::string());
                d.sells.push_back(std::move(ve));
            }
            if (d.creature.empty() || d.sells.size() + (d.resale ? d.resale->max : 0) > 48 || d.sellRate < 0.0 || d.sellRate > 1.0 || d.markup <= 0.0 || d.preferRate < 0.0 ||
                d.preferRate > 1.0 || d.prefers.size() > 16)
            {
                err("vendor " + d.id + ": needs a creature, at most 48 items (resale max included), sell_rate and prefer_rate 0..1, at most 16 prefers and markup > 0");
                continue;
            }
            // A wholesaler never sells for less than it pays: its deepest price (the bulk discount and the
            // largest standing discount, 50%) stays above its best rate.
            if (d.bulk && d.markup * (1.0 - d.bulk->most) * 0.5 <= std::max({d.bulk->sellRate, d.sellRate, d.preferRate}))
            {
                err("vendor " + d.id + ": markup x (1 - bulk most) x 0.5 must stay above what it pays, or buying in bulk and selling back makes gold");
                continue;
            }
            if (d.bank && (!d.sells.empty() || !d.buys.empty()))
            {
                err("vendor " + d.id + ": a banker (\"bank\": true) sells and buys nothing");
                continue;
            }
            if (d.broker && (d.bank || !d.sells.empty() || !d.buys.empty() || !d.prefers.empty()))
            {
                err("vendor " + d.id + ": a Broker (\"broker\": true) sells and buys nothing itself, and isn't a banker");
                continue;
            }
            if ((d.bazaar || d.stall || d.consign) &&
                (d.bank || d.broker || int(d.bazaar) + int(d.stall) + int(d.consign) > 1 || !d.sells.empty() || !d.buys.empty() || !d.prefers.empty()))
            {
                err("vendor " + d.id + ": a Bazaar Steward (\"bazaar\": true), stall merchant (\"stall\": true) or Consigner (\"consign\": true) sells and buys nothing itself, and is nothing else");
                continue;
            }
            m_vendors.push_back(std::move(d));
        }
    }
    catch (const json::exception& e)
    {
        err(std::string("wrong field type: ") + e.what());
    }
    index();
}

void ItemDatabase::index()
{
    m_gearHash.clear();
    m_partHash.clear();
    m_materialHash.clear();
    m_affixHash.clear();
    for (size_t i = 0; i < m_gear.size(); ++i) m_gearHash[hashId(m_gear[i].id)] = i;
    for (size_t i = 0; i < m_parts.size(); ++i) m_partHash[hashId(m_parts[i].id)] = i;
    for (size_t i = 0; i < m_materials.size(); ++i) m_materialHash[hashId(m_materials[i].id)] = i;
    for (size_t i = 0; i < m_affixes.size(); ++i) m_affixHash[hashId(m_affixes[i].id)] = i;
}

void ItemDatabase::validate(const BlockRegistry* blocks, std::vector<std::string>& errors)
{
    // Unique ids across stackable items and parts (both live in inventory slots by id).
    std::set<std::string> ids;
    auto unique = [&](const std::string& kind, const std::string& id)
    {
        if (!ids.insert(id).second) errors.push_back(kind + " '" + id + "': duplicate id");
    };
    for (const auto& i : m_items) unique("item", i.id);
    for (const auto& p : m_parts) unique("part", p.id);
    for (const auto& g : m_gear) unique("gear", g.id);
    std::set<std::string> mats, affixes;
    for (const auto& m : m_materials)
        if (!mats.insert(m.id).second) errors.push_back("material '" + m.id + "': duplicate id");
    for (const auto& a : m_affixes)
    {
        if (!affixes.insert(a.id).second) errors.push_back("affix '" + a.id + "': duplicate id");
        for (const auto& f : a.focus)
            if (!gearFocusFromString(f)) errors.push_back("affix '" + a.id + "': unknown focus '" + f + "' (might, guard, arcane, swift or craft)");
    }
    if (m_gearHash.size() != m_gear.size() || m_partHash.size() != m_parts.size() || m_materialHash.size() != m_materials.size())
        errors.push_back("two ids share a 32-bit hash: rename one");

    for (const auto& m : m_materials)
        if (!m.item.empty() && !item(m.item)) errors.push_back("material '" + m.id + "': unknown item '" + m.item + "'");
    for (const auto& g : m_gear)
        for (const auto& s : g.parts)
            for (const auto& a : s.accepts)
                if (!part(a)) errors.push_back("gear '" + g.id + "' slot '" + s.name + "': unknown part '" + a + "'");
    for (const auto& i : m_items)
    {
        if (i.category == ItemCategory::Rune && !affix(i.affix)) errors.push_back("rune '" + i.id + "': unknown affix '" + i.affix + "'");
        if (i.category == ItemCategory::Prop && blocks && !blocks->find(i.placeBlock))
            errors.push_back("prop '" + i.id + "': unknown block '" + i.placeBlock + "'");
        for (const auto& v : i.variants)
            if (v.name.empty()) errors.push_back("item '" + i.id + "': variant '" + v.id + "' needs a name");
        if (!i.teaches.empty())
        {
            const RecipeDef* r = recipe(i.teaches);
            if (!r) errors.push_back("item '" + i.id + "': teaches unknown recipe '" + i.teaches + "'");
            else if (r->basic) errors.push_back("item '" + i.id + "': teaches '" + i.teaches + "', which everyone knows (set \"basic\": false on it)");
            if (i.consumable) errors.push_back("item '" + i.id + "': a recipe scroll can't also be a consumable");
        }
    }
    // Stage 14: sets name an affix no other set or rune uses, and a seal item.
    std::set<std::string> setIds, setAffixes;
    for (const auto& s : m_sets)
    {
        if (!setIds.insert(s.id).second) errors.push_back("set '" + s.id + "': duplicate id");
        const AffixDef* a = affix(s.affix);
        if (!a) errors.push_back("set '" + s.id + "': unknown affix '" + s.affix + "'");
        else if (!setAffixes.insert(s.affix).second) errors.push_back("set '" + s.id + "': affix '" + s.affix + "' belongs to another set");
        else if (a->slots.empty()) errors.push_back("set '" + s.id + "': its affix '" + s.affix + "' must name its slots");
        if (!item(s.seal)) errors.push_back("set '" + s.id + "': unknown seal item '" + s.seal + "'");
        if (s.level < 1 || s.level > 100) errors.push_back("set '" + s.id + "': level must be 1..100");
        if (s.bonuses.empty()) errors.push_back("set '" + s.id + "': needs at least one bonus");
        for (size_t i = 1; i < s.bonuses.size(); ++i)
            if (s.bonuses[i].pieces == s.bonuses[i - 1].pieces) errors.push_back("set '" + s.id + "': two bonuses for " + std::to_string(s.bonuses[i].pieces) + " pieces");
    }
    for (const auto& i : m_items)
        if (i.category == ItemCategory::Rune && setAffixes.contains(i.affix))
            errors.push_back("rune '" + i.id + "': '" + i.affix + "' is a set affix (sets come from the Artificer)");
    std::set<std::string> lootIds;
    for (const auto& t : m_loot)
    {
        if (!lootIds.insert(t.id).second) errors.push_back("loot table '" + t.id + "': duplicate id");
        for (const auto& e : t.entries)
        {
            const bool ok = e.variant.empty() ? item(e.item) != nullptr : (part(e.item) && material(e.variant));
            if (!ok) errors.push_back("loot table '" + t.id + "': unknown item '" + e.item + (e.variant.empty() ? "" : ":" + e.variant) + "'");
        }
    }
    std::set<std::string> vendorIds;
    static const std::set<std::string> kCats{"material", "refined", "rune", "prop", "misc", "consumable", "mount", "part", "gear"};
    for (auto& v : m_vendors)
    {
        if (!vendorIds.insert(v.id).second) errors.push_back("vendor '" + v.id + "': duplicate id");
        for (auto& e : v.sells)
        {
            if (!e.gear.empty())
            {
                if (const GearDef* gd = gear(e.gear)) // the template's order (JSON objects don't keep theirs)
                    std::stable_sort(e.parts.begin(), e.parts.end(), [&](const VendorEntry::Part& a, const VendorEntry::Part& b)
                    {
                        auto rank = [&](const std::string& slot)
                        { return std::find_if(gd->parts.begin(), gd->parts.end(), [&](const GearPartSlot& s)
                          { return s.name == slot; }) -
                              gd->parts.begin(); };
                        return rank(a.slot) < rank(b.slot);
                    });
                for (const auto& why : gearProblems(*this, std::get<GearInstance>(vendorGoods(e)))) errors.push_back("vendor '" + v.id + "': " + why);
                if (e.stock < -1) errors.push_back("vendor '" + v.id + "': bad stock of '" + e.gear + "'");
                continue;
            }
            const bool ok = e.variant.empty() ? item(e.item) != nullptr : (part(e.item) && material(e.variant));
            if (!ok || e.count == 0 || e.stock < -1) errors.push_back("vendor '" + v.id + "': bad item '" + e.item + "'");
        }
        for (const auto& c : v.buys)
            if (!kCats.contains(c)) errors.push_back("vendor '" + v.id + "': unknown category '" + c + "' in buys");
        // Stage 13: a kind is a category, a gear slot kind, a material category or an item tag.
        for (const auto& k : v.prefers)
        {
            static const std::set<std::string> kSlotKinds{"weapon", "armour", "tool", "jewellery", "affixed"}; // affixed: Stage 13 milestone 4
            bool known = kCats.contains(k) || kSlotKinds.contains(k) || materialCategoryFromString(k).has_value();
            for (const auto& it : m_items) known = known || std::find(it.tags.begin(), it.tags.end(), k) != it.tags.end();
            if (!known) errors.push_back("vendor '" + v.id + "': unknown kind '" + k + "' in prefers");
        }
    }
    for (const auto& it : m_items)
        for (const auto& t : it.tags)
            if (t.empty() || t.size() > 24 || !std::all_of(t.begin(), t.end(), [](char ch)
            { return (ch >= 'a' && ch <= 'z') || ch == '_'; }))
                errors.push_back("item '" + it.id + "': tag '" + t + "' must be 1-24 lowercase letters or _");
    // Block gather / loot references (blocks are parsed before items).
    if (blocks)
        for (size_t id = 1; id < blocks->size(); ++id)
        {
            const BlockDef& b = blocks->def(static_cast<MaterialId>(id));
            if (b.gather)
            {
                if (!blocks->find(b.gather->depleted)) errors.push_back("block '" + b.name + "': gather.depleted '" + b.gather->depleted + "' is not a block");
                for (const auto& d : b.gather->drops)
                    if (!item(d.item)) errors.push_back("block '" + b.name + "': gather drop '" + d.item + "' is not an item");
            }
            if (b.loot)
            {
                if (!blocks->find(b.loot->opened)) errors.push_back("block '" + b.name + "': loot.opened '" + b.loot->opened + "' is not a block");
                if (!lootTable(b.loot->table)) errors.push_back("block '" + b.name + "': unknown loot table '" + b.loot->table + "'");
            }
        }
    for (const auto& r : m_recipes)
    {
        for (const auto& a : r.inputs)
            if (!item(a.item)) errors.push_back("recipe '" + r.id + "': unknown input '" + a.item + "'");
        for (const auto& a : r.outputs)
            if (!item(a.item)) errors.push_back("recipe '" + r.id + "': unknown output '" + a.item + "'");
        if (blocks && !r.station.empty() && !blocks->find(r.station))
            errors.push_back("recipe '" + r.id + "': unknown station block '" + r.station + "'");
        // Add-ins (Stage 10): an item, a count, and a variant the first output has.
        const StackItemDef* out = r.outputs.empty() ? nullptr : item(r.outputs.front().item);
        std::set<std::string> seen;
        for (const auto& a : r.addIns)
        {
            if (!item(a.item)) errors.push_back("recipe '" + r.id + "': unknown add-in '" + a.item + "'");
            if (!seen.insert(a.item).second) errors.push_back("recipe '" + r.id + "': add-in '" + a.item + "' twice");
            if (a.count < 1 || a.count > 64) errors.push_back("recipe '" + r.id + "': add-in '" + a.item + "' count must be 1..64");
            if (!out || !out->variant(a.variant))
                errors.push_back("recipe '" + r.id + "': add-in '" + a.item + "' makes variant '" + a.variant + "', which " + (out ? out->id : std::string("the output")) + " doesn't have");
        }
    }
}

bool ItemDatabase::load(const vfs::Vfs& vfs, const BlockRegistry* blocks, std::string* error)
{
    std::vector<std::string> errors;
    for (const char* dir : {"assets:/data/items", "assets:/data/loot", "assets:/data/vendors"})
        for (const auto& path : vfs.list(dir))
            if (path.ends_with(".json")) parse(vfs.readText(path).value_or(""), path, errors);
    validate(blocks, errors);
    if (!errors.empty())
    {
        if (error) *error = errors.front();
        return false;
    }
    return true;
}

template <class T>
static const T* findById(const std::vector<T>& v, std::string_view id)
{
    for (const auto& x : v)
        if (x.id == id) return &x;
    return nullptr;
}

const MaterialDef* ItemDatabase::material(std::string_view id) const { return findById(m_materials, id); }
const PartDef* ItemDatabase::part(std::string_view id) const { return findById(m_parts, id); }
const GearDef* ItemDatabase::gear(std::string_view id) const { return findById(m_gear, id); }
const StackItemDef* ItemDatabase::item(std::string_view id) const { return findById(m_items, id); }
const AffixDef* ItemDatabase::affix(std::string_view id) const { return findById(m_affixes, id); }
const RecipeDef* ItemDatabase::recipe(std::string_view id) const { return findById(m_recipes, id); }
const VendorDef* ItemDatabase::vendor(std::string_view id) const { return findById(m_vendors, id); }
const SetDef* ItemDatabase::set(std::string_view id) const { return findById(m_sets, id); }

const SetDef* ItemDatabase::setOfAffix(std::string_view affixId) const
{
    if (affixId.empty()) return nullptr;
    for (const auto& s : m_sets)
        if (s.affix == affixId) return &s;
    return nullptr;
}

u32 ItemDatabase::valueOf(std::string_view itemId, std::string_view variant) const
{
    if (variant.empty())
    {
        const StackItemDef* d = item(itemId);
        return d ? d->value : 0;
    }
    // A part: its material units at the material's item value, plus a little for the work.
    const PartDef* p = part(itemId);
    const MaterialDef* m = material(variant);
    if (!p || !m) return 0;
    const u32 unit = m->item.empty() ? 4u : std::max<u32>(1, valueOf(m->item));
    return static_cast<u32>(p->cost) * unit + 5u;
}
const LootTable* ItemDatabase::lootTable(std::string_view id) const { return findById(m_loot, id); }

const MaterialDef* ItemDatabase::materialForItem(std::string_view itemId) const
{
    for (const auto& m : m_materials)
        if (m.item == itemId) return &m;
    return nullptr;
}

const GearDef* ItemDatabase::gearByHash(u32 h) const
{
    auto it = m_gearHash.find(h);
    return it == m_gearHash.end() ? nullptr : &m_gear[it->second];
}
const PartDef* ItemDatabase::partByHash(u32 h) const
{
    auto it = m_partHash.find(h);
    return it == m_partHash.end() ? nullptr : &m_parts[it->second];
}
const MaterialDef* ItemDatabase::materialByHash(u32 h) const
{
    auto it = m_materialHash.find(h);
    return it == m_materialHash.end() ? nullptr : &m_materials[it->second];
}
const AffixDef* ItemDatabase::affixByHash(u32 h) const
{
    auto it = m_affixHash.find(h);
    return it == m_affixHash.end() ? nullptr : &m_affixes[it->second];
}

std::string ItemDatabase::displayName(std::string_view itemId, std::string_view variant) const
{
    if (const auto* p = part(itemId))
    {
        const auto* m = material(variant);
        return (m ? m->name + " " : std::string()) + p->name;
    }
    if (const auto* i = item(itemId))
    {
        std::string name; // Stage 10: "Potent Minor Healing Potion"
        for (const auto& id : splitVariant(variant))
            if (const ItemVariant* v = i->variant(id)) name += v->name + " ";
        return name + i->name;
    }
    return std::string(itemId);
}

const ItemVariant* StackItemDef::variant(std::string_view variantId) const
{
    for (const auto& v : variants)
        if (v.id == variantId) return &v;
    return nullptr;
}

const RecipeDef::AddIn* RecipeDef::addIn(std::string_view item) const
{
    for (const auto& a : addIns)
        if (a.item == item) return &a;
    return nullptr;
}

std::vector<std::string> ItemDatabase::splitVariant(std::string_view variant)
{
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= variant.size() && !variant.empty())
    {
        const size_t plus = variant.find('+', start);
        const std::string_view part = variant.substr(start, plus == std::string_view::npos ? std::string_view::npos : plus - start);
        if (!part.empty()) out.emplace_back(part);
        if (plus == std::string_view::npos) break;
        start = plus + 1;
    }
    return out;
}

std::string ItemDatabase::joinVariant(std::vector<std::string> ids)
{
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    std::string out;
    for (const auto& id : ids) out += (out.empty() ? "" : "+") + id;
    return out;
}

ConsumableDef ItemDatabase::consumable(const StackItemDef& item, std::string_view variant) const
{
    ConsumableDef c = item.consumable.value_or(ConsumableDef{});
    for (const auto& id : splitVariant(variant))
        if (const ItemVariant* v = item.variant(id))
        {
            c.heal += v->heal;
            c.mana += v->mana;
            c.stamina += v->stamina;
            for (const auto& s : v->applyStatus)
                if (std::find(c.applyStatus.begin(), c.applyStatus.end(), s) == c.applyStatus.end()) c.applyStatus.push_back(s);
        }
    return c;
}

u32 ItemDatabase::maxStack(std::string_view itemId) const
{
    if (const auto* i = item(itemId)) return i->maxStack;
    if (part(itemId)) return 16;
    return 1;
}

} // namespace bq
