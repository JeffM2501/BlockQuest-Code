#include "bq/edit/ClassesDocument.h"

#include "bq/combat/CombatData.h"
#include "bq/edit/VfxDocument.h"
#include "bq/items/ItemData.h"
#include "bq/vfs/Vfs.h"

#include <algorithm>
#include <set>

namespace bq::edit
{

namespace
{

std::string str(const ClassJson& o, const char* k) { return o.is_object() && o.contains(k) && o[k].is_string() ? o[k].get<std::string>() : std::string(); }

std::string quoted(const std::string& k) { return ClassJson(k).dump(); }

bool scalar(const ClassJson& v) { return !v.is_object() && !v.is_array(); }

// One entry as a block: its scalar keys on the first line, each map or list on a line of its own;
// a map of maps (a set's bonuses) a key a line.
std::string block(const ClassJson& e, const std::string& pad)
{
    if (!e.is_object()) return pad + vfxInline(e);
    std::string first, rest;
    for (const auto& [k, v] : e.items())
    {
        if (scalar(v))
        {
            first += (first.empty() ? "" : ", ") + quoted(k) + ": " + vfxInline(v);
            continue;
        }
        rest += ",\n" + pad + "  " + quoted(k) + ": ";
        const bool nested = v.is_object() && !v.empty() && std::all_of(v.begin(), v.end(), [](const ClassJson& x)
        { return x.is_object(); });
        if (!nested)
        {
            rest += vfxInline(v);
            continue;
        }
        rest += "{\n";
        size_t n = 0;
        for (const auto& [bk, bv] : v.items()) rest += pad + "    " + quoted(bk) + ": " + vfxInline(bv) + (++n < v.size() ? ",\n" : "\n");
        rest += pad + "  }";
    }
    if (first.empty() && !rest.empty()) rest.erase(0, 1); // no scalar keys: the first map opens the block
    return pad + "{ " + first + rest + " }";
}

std::string saveTrees(const ClassJson& list)
{
    std::string out = "[\n";
    for (size_t t = 0; t < list.size(); ++t)
    {
        const ClassJson& tree = list[t];
        out += "    { " + quoted("class") + ": " + vfxInline(tree.value("class", ClassJson(""))) + ", " + quoted("branches") + ": [\n";
        const ClassJson branches = tree.contains("branches") && tree["branches"].is_array() ? tree["branches"] : ClassJson::array();
        for (size_t b = 0; b < branches.size(); ++b)
        {
            const ClassJson& br = branches[b];
            std::string head;
            for (const auto& [k, v] : br.items())
                if (k != "talents") head += (head.empty() ? "" : ", ") + quoted(k) + ": " + vfxInline(v);
            out += "      { " + head + (head.empty() ? "" : ", ") + quoted("talents") + ": [\n";
            const ClassJson talents = br.contains("talents") && br["talents"].is_array() ? br["talents"] : ClassJson::array();
            for (size_t i = 0; i < talents.size(); ++i) out += "        " + vfxInline(talents[i]) + (i + 1 < talents.size() ? ",\n" : "\n");
            out += std::string("      ] }") + (b + 1 < branches.size() ? ",\n" : "\n");
        }
        // Keys of the tree other than class and branches go last, on the closing line.
        std::string tail;
        for (const auto& [k, v] : tree.items())
            if (k != "class" && k != "branches") tail += ", " + quoted(k) + ": " + vfxInline(v);
        out += "    ]" + tail + " }" + (t + 1 < list.size() ? ",\n" : "\n");
    }
    return out + "  ]";
}

} // namespace

const char* nameOf(ClassSection s)
{
    switch (s)
    {
        case ClassSection::Classes: return "Classes";
        case ClassSection::Kits: return "Kits";
        case ClassSection::Talents: return "Talents";
        case ClassSection::Sets: return "Sets";
    }
    return "?";
}

const char* sectionKey(ClassSection s)
{
    switch (s)
    {
        case ClassSection::Classes: return "classes";
        case ClassSection::Kits: return "kits";
        case ClassSection::Talents: return "talent_trees";
        case ClassSection::Sets: return "sets";
    }
    return "";
}

void ClassesDocument::newFile()
{
    ClassJson j = ClassJson::object();
    j["classes"] = ClassJson::array();
    reset(std::move(j));
}

bool ClassesDocument::load(std::string_view text, std::string* error)
{
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    ClassJson j = ClassJson::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object())
    {
        if (error) *error = "not a JSON object";
        return false;
    }
    for (ClassSection s : kClassSections)
        if (j.contains(sectionKey(s)) && !j[sectionKey(s)].is_array())
        {
            if (error) *error = std::string("\"") + sectionKey(s) + "\" isn't a list";
            return false;
        }
    reset(std::move(j));
    return true;
}

std::string ClassesDocument::save() const
{
    const ClassJson& j = state();
    std::string out = "{\n";
    size_t n = 0;
    for (const auto& [k, v] : j.items())
    {
        out += "  " + quoted(k) + ": ";
        if (k == "talent_trees" && v.is_array() && !v.empty()) out += saveTrees(v);
        else if ((k == "classes" || k == "kits" || k == "sets") && v.is_array() && !v.empty())
        {
            out += "[\n";
            for (size_t i = 0; i < v.size(); ++i) out += block(v[i], "    ") + (i + 1 < v.size() ? ",\n" : "\n");
            out += "  ]";
        }
        else if (v.is_array() && !v.empty() && v[0].is_object())
        {
            out += "[\n";
            for (size_t i = 0; i < v.size(); ++i) out += "    " + vfxInline(v[i]) + (i + 1 < v.size() ? ",\n" : "\n");
            out += "  ]";
        }
        else if (v.is_object() && !v.empty())
        {
            out += "{\n";
            size_t m = 0;
            for (const auto& [pk, pv] : v.items()) out += "    " + quoted(pk) + ": " + vfxInline(pv) + (++m < v.size() ? ",\n" : "\n");
            out += "  }";
        }
        else out += vfxInline(v);
        out += ++n < j.size() ? ",\n" : "\n";
    }
    return out + "}\n";
}

bool ClassesDocument::has(ClassSection s) const { return state().contains(sectionKey(s)); }

std::vector<std::string> ClassesDocument::ids(ClassSection s) const
{
    std::vector<std::string> out;
    const ClassJson& j = state();
    if (!j.contains(sectionKey(s))) return out;
    if (s != ClassSection::Talents)
    {
        for (const auto& e : j[sectionKey(s)]) out.push_back(str(e, "id"));
        return out;
    }
    for (const auto& tree : j["talent_trees"])
        if (tree.contains("branches") && tree["branches"].is_array())
            for (const auto& b : tree["branches"])
                if (b.contains("talents") && b["talents"].is_array())
                    for (const auto& t : b["talents"]) out.push_back(str(t, "id"));
    return out;
}

const ClassJson* ClassesDocument::find(const ClassJson& root, ClassSection s, const std::string& id) const
{
    if (id.empty() || !root.contains(sectionKey(s))) return nullptr;
    if (s != ClassSection::Talents)
    {
        for (const auto& e : root[sectionKey(s)])
            if (str(e, "id") == id) return &e;
        return nullptr;
    }
    for (const auto& tree : root["talent_trees"])
        if (tree.contains("branches") && tree["branches"].is_array())
            for (const auto& b : tree["branches"])
                if (b.contains("talents") && b["talents"].is_array())
                    for (const auto& t : b["talents"])
                        if (str(t, "id") == id) return &t;
    return nullptr;
}

ClassJson* ClassesDocument::find(ClassJson& root, ClassSection s, const std::string& id)
{
    return const_cast<ClassJson*>(static_cast<const ClassesDocument*>(this)->find(static_cast<const ClassJson&>(root), s, id));
}

const ClassJson* ClassesDocument::entry(ClassSection s, const std::string& id) const { return find(state(), s, id); }

std::pair<std::string, std::string> ClassesDocument::talentPlace(const std::string& id) const
{
    const ClassJson& j = state();
    if (!j.contains("talent_trees")) return {};
    for (const auto& tree : j["talent_trees"])
        if (tree.contains("branches") && tree["branches"].is_array())
            for (const auto& b : tree["branches"])
                if (b.contains("talents") && b["talents"].is_array())
                    for (const auto& t : b["talents"])
                        if (str(t, "id") == id) return {str(tree, "class"), str(b, "id")};
    return {};
}

std::vector<std::string> ClassesDocument::trees() const
{
    std::vector<std::string> out;
    if (state().contains("talent_trees"))
        for (const auto& tree : state()["talent_trees"]) out.push_back(str(tree, "class"));
    return out;
}

std::vector<std::string> ClassesDocument::branches(const std::string& tree) const
{
    std::vector<std::string> out;
    if (state().contains("talent_trees"))
        for (const auto& t : state()["talent_trees"])
            if (str(t, "class") == tree && t.contains("branches") && t["branches"].is_array())
                for (const auto& b : t["branches"]) out.push_back(str(b, "id"));
    return out;
}

bool ClassesDocument::set(ClassSection s, const std::string& id, const std::string& key, const ClassJson& value, u64 mergeKey)
{
    const ClassJson* e = entry(s, id);
    if (!e || key.empty()) return false;
    if (value.is_null() ? !e->contains(key) : (e->contains(key) && (*e)[key] == value)) return false;
    if (key == "id")
    {
        if (!value.is_string() || value.get<std::string>().empty()) return false;
        const auto all = ids(s);
        if (std::find(all.begin(), all.end(), value.get<std::string>()) != all.end()) return false;
    }
    ClassJson* out = find(edit("Set " + key, mergeKey), s, id);
    if (value.is_null()) out->erase(key);
    else (*out)[key] = value;
    return true;
}

bool ClassesDocument::add(ClassSection s, const std::string& id)
{
    if (s == ClassSection::Talents || id.empty() || entry(s, id)) return false;
    ClassJson e = ClassJson::object();
    e["id"] = id;
    e["name"] = id;
    if (s == ClassSection::Sets)
    {
        e["affix"] = id;
        e["seal"] = id + "_seal";
        e["bonuses"] = ClassJson::object();
    }
    ClassJson& root = edit("Add " + id);
    if (!root.contains(sectionKey(s))) root[sectionKey(s)] = ClassJson::array();
    root[sectionKey(s)].push_back(std::move(e));
    return true;
}

bool ClassesDocument::addTalent(const std::string& tree, const std::string& branch, const std::string& id, int row)
{
    if (id.empty() || entry(ClassSection::Talents, id)) return false;
    const auto bs = branches(tree);
    if (std::find(bs.begin(), bs.end(), branch) == bs.end()) return false;
    ClassJson t = ClassJson::object();
    t["id"] = id;
    t["name"] = id;
    t["row"] = std::clamp(row, 1, 5);
    t["ranks"] = 1;
    t["description"] = "";
    for (auto& tj : edit("Add talent " + id)["talent_trees"])
        if (str(tj, "class") == tree)
            for (auto& b : tj["branches"])
                if (str(b, "id") == branch)
                {
                    if (!b.contains("talents")) b["talents"] = ClassJson::array();
                    b["talents"].push_back(std::move(t));
                    return true;
                }
    return false; // unreachable: the branch was found above
}

bool ClassesDocument::remove(ClassSection s, const std::string& id)
{
    if (!entry(s, id)) return false;
    ClassJson& root = edit("Remove " + id);
    auto drop = [&](ClassJson& list)
    {
        for (auto it = list.begin(); it != list.end(); ++it)
            if (str(*it, "id") == id)
            {
                list.erase(it);
                return true;
            }
        return false;
    };
    if (s != ClassSection::Talents) return drop(root[sectionKey(s)]);
    for (auto& tree : root["talent_trees"])
        for (auto& b : tree["branches"])
            if (b.contains("talents") && drop(b["talents"])) return true;
    return false;
}

std::vector<std::pair<std::string, std::string>> ClassesDocument::scripts() const
{
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto& id : ids(ClassSection::Talents))
        if (const ClassJson* t = entry(ClassSection::Talents, id); t && !str(*t, "script").empty()) out.emplace_back("talent " + id, str(*t, "script"));
    if (state().contains("sets"))
        for (const auto& s : state()["sets"])
            if (s.contains("bonuses") && s["bonuses"].is_object())
                for (const auto& [n, b] : s["bonuses"].items())
                    if (!str(b, "script").empty()) out.emplace_back("set " + str(s, "id") + " bonus " + n, str(b, "script"));
    return out;
}

std::vector<std::string> ClassesDocument::problems(const vfs::Vfs& vfs, const std::string& self, const BlockRegistry* blocks, const ItemDatabase& items) const
{
    std::vector<std::string> errors;
    const std::string text = save();
    const std::string name = self.empty() ? std::string("this file") : self;
    static const std::set<std::string> kCombat{"progression", "classes", "kits", "talent_trees", "abilities", "statuses", "creatures", "spawn_tables"};
    static const std::set<std::string> kItems{"sets", "affixes", "items", "materials", "parts", "gear", "recipes", "loot_tables", "vendors"};
    bool combat = false, itemSections = false;
    for (const auto& [k, v] : state().items())
    {
        combat |= kCombat.contains(k);
        itemSections |= kItems.contains(k);
    }
    ItemDatabase db;
    if (itemSections)
    {
        for (const char* dir : {"assets:/data/items", "assets:/data/loot", "assets:/data/vendors"})
            for (const auto& path : vfs.list(dir))
                if (path.ends_with(".json") && path != self) db.parse(vfs.readText(path).value_or(""), path, errors);
        db.parse(text, name, errors);
        db.validate(blocks, errors);
    }
    if (combat)
    {
        CombatDatabase cdb;
        for (const char* dir : {"assets:/data/classes", "assets:/data/abilities", "assets:/data/statuses", "assets:/data/creatures", "assets:/data/spawns"})
            for (const auto& path : vfs.list(dir))
                if (path.ends_with(".json") && path != self) cdb.parse(vfs.readText(path).value_or(""), path, errors);
        cdb.parse(text, name, errors);
        cdb.validate(itemSections ? &db : &items, errors);
    }
    for (const auto& [where, path] : scripts())
        if (!vfs.readText(path)) errors.push_back(where + ": script '" + path + "' not found");
    return errors;
}

} // namespace bq::edit
