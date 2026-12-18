#include "bq/edit/TableDocument.h"

#include "bq/game/GameContent.h"

#include <algorithm>
#include <format>
#include <set>

namespace bq::edit
{

namespace
{

bool knownItemId(const ItemDatabase& items, std::string_view id)
{
    return items.item(id) || items.part(id) || items.gear(id);
}

const TableJson* findArrayConst(const TableJson& root, const std::string& arrayKey)
{
    if (!root.is_object()) return nullptr;
    auto it = root.find(arrayKey);
    return (it != root.end() && it->is_array()) ? &*it : nullptr;
}

TableJson* findArrayMut(TableJson& root, const std::string& arrayKey)
{
    if (!root.is_object()) return nullptr;
    auto it = root.find(arrayKey);
    return (it != root.end() && it->is_array()) ? &*it : nullptr;
}

std::string uniqueCopyId(const TableJson& arr, const std::string& base)
{
    auto taken = [&](const std::string& candidate)
    {
        for (const auto& r : arr)
            if (r.is_object() && r.value("id", std::string()) == candidate) return true;
        return false;
    };
    std::string seed = base.empty() ? "entry" : base;
    if (!taken(seed + "_copy")) return seed + "_copy";
    for (int i = 2;; ++i)
        if (auto c = std::format("{}_copy_{}", seed, i); !taken(c)) return c;
}

} // namespace

TableJson newSpawnTableJson(const std::string& id)
{
    TableJson t = TableJson::object();
    t["id"] = id;
    t["count"] = TableJson::array({1, 2});
    t["spread"] = 2.5;
    t["entries"] = TableJson::array({TableJson{{"creature", "wolf"}, {"weight", 1}}});
    return t;
}

void TableDocument::newFile(const std::string& arrayKey)
{
    TableJson j = TableJson::object();
    if (arrayKey == "spawn_tables") j[arrayKey] = TableJson::array({newSpawnTableJson("new_spawn")});
    else if (!arrayKey.empty()) j[arrayKey] = TableJson::array();
    reset(std::move(j));
}

bool TableDocument::load(std::string_view text, std::string* error)
{
    auto j = TableJson::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object())
    {
        if (error) *error = "expected a JSON object";
        return false;
    }
    reset(std::move(j));
    return true;
}

std::string TableDocument::save() const
{
    std::string out = state().dump(2);
    out.push_back('\n');
    return out;
}

std::vector<std::string> TableDocument::arrayKeys() const
{
    std::vector<std::string> keys;
    if (!state().is_object()) return keys;
    for (auto it = state().begin(); it != state().end(); ++it)
        if (it.value().is_array()) keys.push_back(it.key());
    return keys;
}

std::string TableDocument::primaryArrayKey() const
{
    if (!state().is_object()) return {};
    std::string firstArray;
    for (auto it = state().begin(); it != state().end(); ++it)
    {
        if (!it.value().is_array()) continue;
        if (firstArray.empty()) firstArray = it.key();
        if (!it.value().empty() && it.value()[0].is_object()) return it.key();
    }
    return firstArray;
}

size_t TableDocument::rowCount(const std::string& arrayKey) const
{
    const TableJson* arr = findArrayConst(state(), arrayKey);
    return arr ? arr->size() : 0;
}

const TableJson* TableDocument::row(const std::string& arrayKey, size_t index) const
{
    const TableJson* arr = findArrayConst(state(), arrayKey);
    if (!arr || index >= arr->size()) return nullptr;
    return &(*arr)[index];
}

std::string TableDocument::rowLabel(const std::string& arrayKey, size_t index) const
{
    const TableJson* r = row(arrayKey, index);
    if (!r) return {};
    if (r->is_object())
    {
        if (auto it = r->find("id"); it != r->end())
        {
            if (it->is_string() && !it->get_ref<const std::string&>().empty()) return it->get_ref<const std::string&>();
            if (it->is_number_integer())
            {
                const auto nameIt = r->find("name");
                if (nameIt != r->end() && nameIt->is_string()) return std::format("{} ({})", nameIt->get_ref<const std::string&>(), it->get<i64>());
                return std::format("#{}", it->get<i64>());
            }
        }
        if (auto it = r->find("name"); it != r->end() && it->is_string() && !it->get_ref<const std::string&>().empty())
            return it->get_ref<const std::string&>();
    }
    else if (r->is_string()) return r->get<std::string>();
    return std::format("[{}]", index);
}

int TableDocument::findRowById(const std::string& arrayKey, const std::string& id) const
{
    const TableJson* arr = findArrayConst(state(), arrayKey);
    if (!arr) return -1;
    for (size_t i = 0; i < arr->size(); ++i)
    {
        const auto& r = (*arr)[i];
        if (r.is_object() && r.value("id", std::string()) == id) return static_cast<int>(i);
    }
    return -1;
}

bool TableDocument::addRow(const std::string& arrayKey, const TableJson& value)
{
    if (arrayKey.empty()) return false;
    TableJson& root = edit("Add " + arrayKey + " row");
    if (!root.contains(arrayKey) || !root[arrayKey].is_array()) root[arrayKey] = TableJson::array();
    root[arrayKey].push_back(value);
    return true;
}

bool TableDocument::duplicateRow(const std::string& arrayKey, size_t index, const std::string& newId)
{
    const TableJson* arr = findArrayConst(state(), arrayKey);
    if (!arr || index >= arr->size()) return false;
    TableJson copy = (*arr)[index];
    if (copy.is_object() && copy.contains("id") && copy["id"].is_string())
        copy["id"] = newId.empty() ? uniqueCopyId(*arr, copy["id"].get<std::string>()) : newId;
    TableJson& root = edit("Duplicate row");
    auto& mutArr = root[arrayKey];
    mutArr.insert(mutArr.begin() + static_cast<ptrdiff_t>(index + 1), std::move(copy));
    return true;
}

bool TableDocument::removeRow(const std::string& arrayKey, size_t index)
{
    const TableJson* arr = findArrayConst(state(), arrayKey);
    if (!arr || index >= arr->size()) return false;
    TableJson& root = edit("Delete row");
    auto& mutArr = root[arrayKey];
    mutArr.erase(mutArr.begin() + static_cast<ptrdiff_t>(index));
    return true;
}

bool TableDocument::moveRow(const std::string& arrayKey, size_t index, int delta)
{
    const TableJson* arr = findArrayConst(state(), arrayKey);
    if (!arr || index >= arr->size() || delta == 0) return false;
    const ptrdiff_t target = static_cast<ptrdiff_t>(index) + delta;
    if (target < 0 || target >= static_cast<ptrdiff_t>(arr->size())) return false;
    TableJson& root = edit("Reorder row");
    auto& mutArr = root[arrayKey];
    std::swap(mutArr[index], mutArr[static_cast<size_t>(target)]);
    return true;
}

bool TableDocument::setRow(const std::string& arrayKey, size_t index, const TableJson& value, std::string label, u64 mergeKey)
{
    const TableJson* cur = row(arrayKey, index);
    if (!cur || *cur == value) return false;
    TableJson& root = edit(std::move(label), mergeKey);
    root[arrayKey][index] = value;
    return true;
}

bool TableDocument::setRowField(const std::string& arrayKey, size_t index, const std::string& key, const TableJson& value, u64 mergeKey)
{
    const TableJson* cur = row(arrayKey, index);
    if (!cur || !cur->is_object()) return false;
    if (value.is_null())
    {
        if (!cur->contains(key)) return false;
        TableJson& root = edit("Remove " + key, mergeKey);
        root[arrayKey][index].erase(key);
        return true;
    }
    if (auto it = cur->find(key); it != cur->end() && *it == value) return false;
    TableJson& root = edit("Edit " + key, mergeKey);
    root[arrayKey][index][key] = value;
    return true;
}

bool TableDocument::setRootField(const std::string& key, const TableJson& value, u64 mergeKey)
{
    if (!state().is_object()) return false;
    if (auto it = state().find(key); it != state().end() && *it == value) return false;
    TableJson& root = edit("Edit " + key, mergeKey);
    root[key] = value;
    return true;
}

bool TableDocument::removeRootField(const std::string& key)
{
    if (!state().is_object() || !state().contains(key)) return false;
    TableJson& root = edit("Remove " + key);
    root.erase(key);
    return true;
}

bool TableDocument::validate(const GameContent* content, std::string_view sourcePath, std::vector<std::string>& errors) const
{
    errors.clear();
    const auto& root = state();
    if (!root.is_object())
    {
        errors.push_back("root must be a JSON object");
        return false;
    }
    (void)sourcePath;

    // 1. spawn_tables
    if (const TableJson* spawns = findArrayConst(root, "spawn_tables"))
    {
        std::set<std::string> seenIds;
        for (size_t i = 0; i < spawns->size(); ++i)
        {
            const auto& t = (*spawns)[i];
            if (!t.is_object())
            {
                errors.push_back(std::format("spawn_tables[{}]: expected an object", i));
                continue;
            }
            const std::string id = t.value("id", std::string());
            if (id.empty()) errors.push_back(std::format("spawn_tables[{}]: missing 'id'", i));
            else if (!seenIds.insert(id).second) errors.push_back(std::format("spawn table '{}': duplicate id", id));
            const std::string label = id.empty() ? std::format("[{}]", i) : id;

            int cMin = 1, cMax = 1;
            if (t.contains("count"))
            {
                const auto& c = t["count"];
                if (c.is_number_integer()) cMin = cMax = c.get<int>();
                else if (c.is_array() && c.size() == 2 && c[0].is_number_integer() && c[1].is_number_integer())
                {
                    cMin = c[0].get<int>();
                    cMax = c[1].get<int>();
                }
                else errors.push_back(std::format("spawn table '{}': count must be an integer or [min, max]", label));
            }
            if (cMin < 1 || cMax < cMin || cMax > 12)
                errors.push_back(std::format("spawn table '{}': count must be in 1..12 with min <= max", label));

            if (t.contains("spread") && (!t["spread"].is_number() || t["spread"].get<double>() < 0.0))
                errors.push_back(std::format("spawn table '{}': spread must be >= 0", label));
            if (t.contains("respawn_seconds") && (!t["respawn_seconds"].is_number() || t["respawn_seconds"].get<double>() < 0.0))
                errors.push_back(std::format("spawn table '{}': respawn_seconds must be >= 0", label));

            if (!t.contains("entries") || !t["entries"].is_array() || t["entries"].empty())
            {
                errors.push_back(std::format("spawn table '{}': needs at least one entry", label));
            }
            else
            {
                for (size_t j = 0; j < t["entries"].size(); ++j)
                {
                    const auto& e = t["entries"][j];
                    if (!e.is_object())
                    {
                        errors.push_back(std::format("spawn table '{}': entry {} must be an object", label, j));
                        continue;
                    }
                    const std::string cid = e.value("creature", std::string());
                    if (cid.empty()) errors.push_back(std::format("spawn table '{}': entry {} missing 'creature'", label, j));
                    else if (content && !content->combat.creature(cid))
                        errors.push_back(std::format("spawn table '{}': unknown creature '{}'", label, cid));
                    if (e.contains("weight") && (!e["weight"].is_number() || e["weight"].get<double>() <= 0.0))
                        errors.push_back(std::format("spawn table '{}': entry {} weight must be > 0", label, j));
                }
            }
        }
    }

    // 2. loot_tables
    if (const TableJson* loots = findArrayConst(root, "loot_tables"))
    {
        std::set<std::string> seenIds;
        for (size_t i = 0; i < loots->size(); ++i)
        {
            const auto& t = (*loots)[i];
            if (!t.is_object()) continue;
            const std::string id = t.value("id", std::string());
            if (id.empty()) errors.push_back(std::format("loot_tables[{}]: missing 'id'", i));
            else if (!seenIds.insert(id).second) errors.push_back(std::format("loot table '{}': duplicate id", id));
            const int rMin = t.value("rolls_min", 1);
            const int rMax = t.value("rolls_max", 1);
            if (rMin < 0 || rMax < rMin) errors.push_back(std::format("loot table '{}': invalid rolls_min/rolls_max", id));
            if (t.contains("entries") && t["entries"].is_array())
            {
                for (const auto& e : t["entries"])
                {
                    if (!e.is_object()) continue;
                    const std::string item = e.value("item", std::string());
                    if (item.empty()) errors.push_back(std::format("loot table '{}': entry missing 'item'", id));
                    else if (content && !knownItemId(content->items, item))
                        errors.push_back(std::format("loot table '{}': unknown item '{}'", id, item));
                }
            }
        }
    }

    // 3. vendors
    if (const TableJson* vendors = findArrayConst(root, "vendors"))
    {
        std::set<std::string> seenIds;
        for (size_t i = 0; i < vendors->size(); ++i)
        {
            const auto& v = (*vendors)[i];
            if (!v.is_object()) continue;
            const std::string id = v.value("id", std::string());
            if (id.empty()) errors.push_back(std::format("vendors[{}]: missing 'id'", i));
            else if (!seenIds.insert(id).second) errors.push_back(std::format("vendor '{}': duplicate id", id));
            const std::string cid = v.value("creature", std::string());
            if (content && !cid.empty())
            {
                const CreatureDef* c = content->combat.creature(cid);
                if (!c || !c->npc) errors.push_back(std::format("vendor '{}': creature '{}' must exist and be an npc", id, cid));
            }
            const std::string fac = v.value("faction", std::string());
            if (content && !fac.empty() && !content->factions.find(fac))
                errors.push_back(std::format("vendor '{}': unknown faction '{}'", id, fac));
            if (v.contains("sells") && v["sells"].is_array() && content)
            {
                for (const auto& s : v["sells"])
                {
                    if (!s.is_object()) continue;
                    const std::string item = s.value("item", std::string());
                    if (!item.empty() && !knownItemId(content->items, item))
                        errors.push_back(std::format("vendor '{}': unknown item '{}'", id, item));
                }
            }
        }
    }

    // 4. creatures
    if (const TableJson* creatures = findArrayConst(root, "creatures"))
    {
        std::set<std::string> seenIds;
        for (size_t i = 0; i < creatures->size(); ++i)
        {
            const auto& c = (*creatures)[i];
            if (!c.is_object()) continue;
            const std::string id = c.value("id", std::string());
            if (id.empty()) errors.push_back(std::format("creatures[{}]: missing 'id'", i));
            else if (!seenIds.insert(id).second) errors.push_back(std::format("creature '{}': duplicate id", id));
            const std::string ai = c.value("ai", std::string("melee"));
            if (ai != "melee" && ai != "ranged" && ai != "caster" && ai != "support")
                errors.push_back(std::format("creature '{}': ai must be melee, ranged, caster or support", id));
            if (c.value("health", 100) <= 0 || c.value("level", 1) < 1)
                errors.push_back(std::format("creature '{}': health > 0 and level >= 1 required", id));
            if (content)
            {
                const std::string fac = c.value("faction", std::string());
                if (!fac.empty() && !content->factions.find(fac))
                    errors.push_back(std::format("creature '{}': unknown faction '{}'", id, fac));
                const std::string loot = c.value("loot", std::string());
                if (!loot.empty() && !content->items.lootTable(loot))
                    errors.push_back(std::format("creature '{}': unknown loot table '{}'", id, loot));
            }
        }
    }

    // 5. factions
    if (const TableJson* factions = findArrayConst(root, "factions"))
    {
        std::set<std::string> seenIds;
        for (size_t i = 0; i < factions->size(); ++i)
        {
            const auto& f = (*factions)[i];
            if (!f.is_object()) continue;
            const std::string id = f.value("id", std::string());
            if (id.empty()) errors.push_back(std::format("factions[{}]: missing 'id'", i));
            else if (!seenIds.insert(id).second) errors.push_back(std::format("faction '{}': duplicate id", id));
        }
    }

    return errors.empty();
}

} // namespace bq::edit
