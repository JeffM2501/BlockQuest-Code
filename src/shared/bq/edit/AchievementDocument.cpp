#include "bq/edit/AchievementDocument.h"

#include "bq/edit/VfxDocument.h"
#include "bq/game/GameContent.h"
#include "bq/vfs/Vfs.h"

#include <algorithm>
#include <set>

namespace bq::edit
{

namespace
{

AchJson& list(AchJson& j, const char* key)
{
    if (!j.contains(key) || !j[key].is_array()) j[key] = AchJson::array();
    return j[key];
}

const AchJson& listOf(const AchJson& j, const char* key)
{
    static const AchJson empty = AchJson::array();
    return j.contains(key) && j[key].is_array() ? j[key] : empty;
}

std::string idOf(const AchJson& e) { return e.is_object() && e.contains("id") && e["id"].is_string() ? e["id"].get<std::string>() : std::string(); }

std::ptrdiff_t indexOf(const AchJson& arr, const std::string& id)
{
    for (size_t i = 0; i < arr.size(); ++i)
        if (idOf(arr[i]) == id) return static_cast<std::ptrdiff_t>(i);
    return -1;
}

} // namespace

void AchievementDocument::newFile()
{
    AchJson j = AchJson::object();
    j["categories"] = AchJson::array();
    j["achievements"] = AchJson::array();
    reset(std::move(j));
}

bool AchievementDocument::load(std::string_view text, std::string* error)
{
    auto j = AchJson::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object())
    {
        if (error) *error = "not a JSON object";
        return false;
    }
    for (const char* k : {"categories", "achievements"})
    {
        if (!j.contains(k)) j[k] = AchJson::array();
        if (!j[k].is_array())
        {
            if (error) *error = std::string("\"") + k + "\" isn't a list";
            return false;
        }
    }
    reset(std::move(j));
    return true;
}

std::string AchievementDocument::save() const
{
    const AchJson& j = state();
    std::string out = "{\n";
    size_t n = 0;
    for (const auto& [k, v] : j.items())
    {
        out += "  " + AchJson(k).dump() + ": ";
        if ((k == "categories" || k == "achievements") && v.is_array() && !v.empty())
        {
            out += "[\n";
            for (size_t i = 0; i < v.size(); ++i) out += "    " + vfxInline(v[i]) + (i + 1 < v.size() ? ",\n" : "\n");
            out += "  ]";
        }
        else out += vfxInline(v);
        out += ++n < j.size() ? ",\n" : "\n";
    }
    return out + "}\n";
}

std::vector<std::string> AchievementDocument::ids() const
{
    std::vector<std::string> out;
    for (const auto& e : listOf(state(), "achievements")) out.push_back(idOf(e));
    return out;
}

std::vector<std::string> AchievementDocument::categories() const
{
    std::vector<std::string> out;
    for (const auto& e : listOf(state(), "categories")) out.push_back(idOf(e));
    return out;
}

const AchJson* AchievementDocument::entry(const std::string& id) const
{
    const auto& a = listOf(state(), "achievements");
    const auto i = indexOf(a, id);
    return i < 0 ? nullptr : &a[static_cast<size_t>(i)];
}

const AchJson* AchievementDocument::category(const std::string& id) const
{
    const auto& a = listOf(state(), "categories");
    const auto i = indexOf(a, id);
    return i < 0 ? nullptr : &a[static_cast<size_t>(i)];
}

bool AchievementDocument::add(const std::string& id, const std::string& cat)
{
    if (id.empty() || entry(id)) return false;
    AchJson e = AchJson::object();
    e["id"] = id;
    e["name"] = "New achievement";
    e["text"] = "Defeat a creature.";
    e["category"] = cat;
    e["points"] = 10;
    e["kind"] = "kill";
    list(edit("Add " + id), "achievements").push_back(std::move(e));
    return true;
}

bool AchievementDocument::duplicate(const std::string& id, const std::string& newId)
{
    const AchJson* from = entry(id);
    if (!from || newId.empty() || entry(newId)) return false;
    AchJson e = *from;
    e["id"] = newId;
    e.erase("title"); // titles are unique
    auto& a = list(edit("Duplicate " + id), "achievements");
    a.insert(a.begin() + indexOf(a, id) + 1, std::move(e));
    return true;
}

bool AchievementDocument::remove(const std::string& id)
{
    if (!entry(id)) return false;
    auto& a = list(edit("Remove " + id), "achievements");
    a.erase(a.begin() + indexOf(a, id));
    return true;
}

bool AchievementDocument::move(const std::string& id, int delta)
{
    const auto& cur = listOf(state(), "achievements");
    const auto i = indexOf(cur, id), to = i + delta;
    if (i < 0 || to < 0 || to >= static_cast<std::ptrdiff_t>(cur.size())) return false;
    auto& a = list(edit("Move " + id), "achievements");
    std::swap(a[static_cast<size_t>(i)], a[static_cast<size_t>(to)]);
    return true;
}

bool AchievementDocument::set(const std::string& id, const std::string& key, const AchJson& value, u64 mergeKey)
{
    const AchJson* e = entry(id);
    if (!e) return false;
    if (value.is_null() ? !e->contains(key) : (e->contains(key) && (*e)[key] == value)) return false;
    if (key == "id" && (!value.is_string() || value.get<std::string>().empty() || entry(value.get<std::string>()))) return false;
    auto& a = list(edit("Set " + key, mergeKey), "achievements");
    auto& out = a[static_cast<size_t>(indexOf(a, id))];
    if (value.is_null()) out.erase(key);
    else out[key] = value;
    return true;
}

bool AchievementDocument::addCategory(const std::string& id, const std::string& name)
{
    if (id.empty() || category(id)) return false;
    list(edit("Add category " + id), "categories").push_back(AchJson{{"id", id}, {"name", name.empty() ? id : name}});
    return true;
}

bool AchievementDocument::setCategoryName(const std::string& id, const std::string& name, u64 mergeKey)
{
    const AchJson* c = category(id);
    if (!c || (c->contains("name") && (*c)["name"] == name)) return false;
    auto& a = list(edit("Rename category", mergeKey), "categories");
    a[static_cast<size_t>(indexOf(a, id))]["name"] = name;
    return true;
}

bool AchievementDocument::removeCategory(const std::string& id)
{
    if (!category(id)) return false;
    for (const auto& e : listOf(state(), "achievements"))
        if (e.is_object() && e.value("category", std::string()) == id) return false;
    auto& a = list(edit("Remove category " + id), "categories");
    a.erase(a.begin() + indexOf(a, id));
    return true;
}

std::vector<std::string> AchievementDocument::problems(const vfs::Vfs& vfs, const std::string& self, const GameContent& content) const
{
    GameContent c = content;
    c.achievements = {};
    std::string err;
    for (const auto& path : vfs.list("assets:/data/achievements"))
        if (path.ends_with(".json") && path != self && !c.achievements.parse(vfs.readText(path).value_or(""), path, &err)) return {err};
    if (!c.achievements.parse(save(), self.empty() ? std::string("this file") : self, &err)) return {err};
    if (const std::string why = achievementContentError(c); !why.empty()) return {why};
    return {};
}

std::vector<std::string> achievementOfOptions(const GameContent& content, std::string_view kind)
{
    std::set<std::string> out;
    const auto& items = content.items;
    if (kind == "kill")
    {
        for (const auto& cr : content.combat.creatures())
            if (!cr.npc) out.insert(cr.id);
        out.insert({"rare", "boss", "elite", "world_boss"});
    }
    else if (kind == "dungeon")
    {
        for (const auto& d : content.dungeons.dungeons()) out.insert(d.id);
        out.insert("heroic");
    }
    else if (kind == "world_boss")
    {
        for (const auto& cr : content.combat.creatures())
            if (cr.worldBoss) out.insert(cr.id);
    }
    else if (kind == "quest")
    {
        for (const auto& q : content.quests.quests()) out.insert(q.id);
        out.insert("bounty");
    }
    else if (kind == "fish")
    {
        for (const auto& t : content.fishing.tables())
            for (const auto& f : t.catches)
                if (!f.item.empty()) out.insert(f.item);
        out.insert("rare");
    }
    else if (kind == "gather")
    {
        for (const auto& b : content.blocks)
            if (b.gather)
                for (const auto& d : b.gather->drops) out.insert(d.item);
    }
    else if (kind == "craft")
    {
        for (const auto& r : items.recipes())
            for (const auto& o : r.outputs) out.insert(o.item);
        for (const auto& g : items.gearTemplates()) out.insert(g.id);
    }
    else if (kind == "skill")
        for (const auto& s : content.skills.skills()) out.insert(s.id);
    return {out.begin(), out.end()};
}

} // namespace bq::edit
