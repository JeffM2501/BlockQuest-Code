#include "bq/edit/TradeDocuments.h"

#include "bq/combat/CombatData.h"
#include "bq/edit/VfxDocument.h"
#include "bq/items/ItemData.h"
#include "bq/items/NpcMarket.h"
#include "bq/vfs/Vfs.h"

#include <algorithm>
#include <set>

namespace bq::edit
{

namespace
{

bool loadList(std::string_view text, const char* key, TradeJson& out, std::string* error)
{
    auto j = TradeJson::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object())
    {
        if (error) *error = "not a JSON object";
        return false;
    }
    if (!j.contains(key)) j[key] = TradeJson::array();
    if (!j[key].is_array())
    {
        if (error) *error = std::string("\"") + key + "\" isn't a list";
        return false;
    }
    out = std::move(j);
    return true;
}

// Top-level keys one per line; `list` one entry per line (`entry` writes one).
template <class F>
std::string saveList(const TradeJson& j, const char* list, F&& entry)
{
    std::string out = "{\n";
    size_t n = 0;
    for (const auto& [k, v] : j.items())
    {
        out += "  " + TradeJson(k).dump() + ": ";
        if (k == list && v.is_array() && !v.empty())
        {
            out += "[\n";
            for (size_t i = 0; i < v.size(); ++i) out += entry(v[i]) + (i + 1 < v.size() ? ",\n" : "\n");
            out += "  ]";
        }
        else out += vfxInline(v);
        out += ++n < j.size() ? ",\n" : "\n";
    }
    return out + "}\n";
}

} // namespace

// ---- the basket ------------------------------------------------------------------------------

void BasketDocument::newFile()
{
    TradeJson j = TradeJson::object();
    j["basket"] = TradeJson::array();
    reset(std::move(j));
}

bool BasketDocument::load(std::string_view text, std::string* error)
{
    TradeJson j;
    if (!loadList(text, "basket", j, error)) return false;
    reset(std::move(j));
    return true;
}

std::string BasketDocument::save() const
{
    return saveList(state(), "basket", [](const TradeJson& e)
    { return "    " + vfxInline(e); });
}

size_t BasketDocument::size() const { return state()["basket"].size(); }
const TradeJson& BasketDocument::entry(size_t i) const { return state()["basket"][i]; }

std::string BasketDocument::keyOf(const TradeJson& e)
{
    const std::string item = e.is_object() && e.contains("item") && e["item"].is_string() ? e["item"].get<std::string>() : std::string();
    const std::string variant = e.is_object() && e.contains("variant") && e["variant"].is_string() ? e["variant"].get<std::string>() : std::string();
    return variant.empty() ? item : item + ":" + variant;
}

bool BasketDocument::add(const std::string& item, const std::string& variant, u32 lot, u32 dailyVolume)
{
    const std::string key = variant.empty() ? item : item + ":" + variant;
    for (const auto& e : state()["basket"])
        if (keyOf(e) == key) return false;
    TradeJson e = TradeJson::object();
    e["item"] = item;
    if (!variant.empty()) e["variant"] = variant;
    e["lot"] = lot;
    e["daily_volume"] = dailyVolume;
    edit("Add " + key)["basket"].push_back(std::move(e));
    return true;
}

bool BasketDocument::remove(size_t i)
{
    if (i >= size()) return false;
    auto& b = edit("Remove " + keyOf(entry(i)))["basket"];
    b.erase(b.begin() + static_cast<std::ptrdiff_t>(i));
    return true;
}

bool BasketDocument::move(size_t i, int delta)
{
    const auto to = static_cast<std::ptrdiff_t>(i) + delta;
    if (i >= size() || to < 0 || to >= static_cast<std::ptrdiff_t>(size())) return false;
    auto& b = edit("Move " + keyOf(entry(i)))["basket"];
    std::swap(b[i], b[static_cast<size_t>(to)]);
    return true;
}

bool BasketDocument::set(size_t i, const std::string& key, const TradeJson& value, u64 mergeKey)
{
    if (i >= size()) return false;
    const TradeJson& e = entry(i);
    if (value.is_null() ? !e.contains(key) : (e.contains(key) && e[key] == value)) return false;
    auto& out = edit("Set " + key, mergeKey)["basket"][i];
    if (value.is_null()) out.erase(key);
    else out[key] = value;
    return true;
}

std::vector<std::string> BasketDocument::problems(const ItemDatabase& items) const
{
    std::string err;
    if (parseNpcMarket(save(), items, &err)) return {};
    return {err};
}

// ---- a vendors file ----------------------------------------------------------------------------

bool VendorDocument::load(std::string_view text, std::string* error)
{
    TradeJson j;
    if (!loadList(text, "vendors", j, error)) return false;
    reset(std::move(j));
    return true;
}

std::string VendorDocument::save() const
{
    return saveList(state(), "vendors", [](const TradeJson& v)
    {
        if (!v.is_object() || !v.contains("sells") || !v["sells"].is_array() || v["sells"].empty()) return "    " + vfxInline(v);
        TradeJson head = v;
        head.erase("sells");
        std::string s = "    " + vfxInline(head);
        s.pop_back(); // the closing brace: the items it sells follow
        while (!s.empty() && s.back() == ' ') s.pop_back();
        s += ",\n      \"sells\": [\n";
        const auto& sells = v["sells"];
        for (size_t i = 0; i < sells.size(); ++i) s += "        " + vfxInline(sells[i]) + (i + 1 < sells.size() ? ",\n" : "\n");
        return s + "      ] }";
    });
}

std::vector<std::string> VendorDocument::vendorIds() const
{
    std::vector<std::string> out;
    for (const auto& v : state()["vendors"])
        if (v.is_object() && v.contains("id") && v["id"].is_string()) out.push_back(v["id"].get<std::string>());
    return out;
}

const TradeJson* VendorDocument::vendor(const std::string& id) const
{
    for (const auto& v : state()["vendors"])
        if (v.is_object() && v.value("id", std::string()) == id) return &v;
    return nullptr;
}

bool VendorDocument::set(const std::string& id, const std::string& key, const TradeJson& value, u64 mergeKey)
{
    const TradeJson* v = vendor(id);
    if (!v || (value.is_null() ? !v->contains(key) : (v->contains(key) && (*v)[key] == value))) return false;
    for (auto& out : edit("Set " + key, mergeKey)["vendors"])
        if (out.is_object() && out.value("id", std::string()) == id)
        {
            if (value.is_null()) out.erase(key);
            else out[key] = value;
        }
    return true;
}

std::vector<std::string> VendorDocument::problems(const vfs::Vfs& vfs, const std::string& self, const BlockRegistry* blocks, const CombatDatabase& combat) const
{
    std::vector<std::string> errors;
    ItemDatabase db;
    for (const char* dir : {"assets:/data/items", "assets:/data/loot", "assets:/data/vendors"})
        for (const auto& path : vfs.list(dir))
            if (path.ends_with(".json") && path != self) db.parse(vfs.readText(path).value_or(""), path, errors);
    db.parse(save(), self.empty() ? std::string("this file") : self, errors);
    db.validate(blocks, errors);
    for (const auto& v : db.vendors())
        if (const CreatureDef* c = combat.creature(v.creature); !c || !c->npc)
            errors.push_back("vendor '" + v.id + "': creature '" + v.creature + "' must exist and be an npc");
    return errors;
}

std::vector<std::string> tradeKindOptions(const ItemDatabase& items)
{
    std::set<std::string> kinds{"material", "refined", "rune", "prop", "misc", "consumable", "part", "gear", "weapon", "armour", "tool", "jewellery", "affixed",
        "metal", "wood", "hide", "cloth", "gem", "relic"};
    for (const auto& it : items.items())
        for (const auto& t : it.tags) kinds.insert(t);
    return {kinds.begin(), kinds.end()};
}

} // namespace bq::edit
