#include "bq/edit/TownDocument.h"

#include "bq/edit/VfxDocument.h"

namespace bq::edit
{

void TownDocument::newFile()
{
    TownJson j = TownJson::object();
    j["id"] = "new_town";
    j["name"] = "New Town";
    j["tier"] = "town";
    j["script"] = "walled_town";
    j["biomes"] = TownJson::array({"plains"});
    j["weight"] = 1.0;
    j["radius"] = 80;
    j["relief"] = TownJson::array({0, 14});
    j["min_parts"] = 20;
    j["districts"] = TownJson::array({"temple", "market", "crafting", "guard", "wall", "house"});
    j["themes"] = TownJson::object();
    j["params"] = TownJson::object();
    reset(std::move(j));
}

bool TownDocument::load(std::string_view text, std::string* error)
{
    auto j = TownJson::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object())
    {
        if (error) *error = "not a JSON object";
        return false;
    }
    reset(std::move(j));
    return true;
}

std::string TownDocument::save() const
{
    const auto& j = state();
    std::string out = "{\n";
    size_t i = 0;
    for (const auto& [k, v] : j.items())
    {
        out += "  " + TownJson(k).dump() + ": ";
        if (k == "params" && v.is_object() && !v.empty())
        {
            out += "{\n";
            size_t n = 0;
            for (const auto& [pk, pv] : v.items())
                out += "    " + TownJson(pk).dump() + ": " + vfxInline(pv) + (++n < v.size() ? ",\n" : "\n");
            out += "  }";
        }
        else out += vfxInline(v);
        out += ++i < j.size() ? ",\n" : "\n";
    }
    return out + "}\n";
}

std::string TownDocument::id() const
{
    const auto* v = value("id");
    return v && v->is_string() ? v->get<std::string>() : std::string();
}

const TownJson* TownDocument::value(const std::string& key) const
{
    const auto& j = state();
    if (!j.is_object()) return nullptr;
    auto it = j.find(key);
    return it == j.end() ? nullptr : &*it;
}

bool TownDocument::set(const std::string& key, const TownJson& value, u64 mergeKey)
{
    const auto* cur = this->value(key);
    if (value.is_null() ? cur == nullptr : (cur && *cur == value)) return false;
    auto& j = edit("Set " + key, mergeKey);
    if (value.is_null()) j.erase(key);
    else j[key] = value;
    return true;
}

bool TownDocument::validate(const TownDatabase& base, TownDef& out, std::vector<std::string>& errors) const
{
    TownDatabase one;
    one.parseTown(state().dump(), id().empty() ? "editor" : id(), errors);
    if (!errors.empty() || one.towns().empty()) return false;
    TownDatabase copy = base;
    std::string err;
    if (!copy.upsert(one.towns().front(), &err))
    {
        errors.push_back(err);
        return false;
    }
    out = *copy.find(one.towns().front().id);
    return true;
}

} // namespace bq::edit
