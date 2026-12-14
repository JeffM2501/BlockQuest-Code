#include "bq/edit/QuestDocument.h"

#include "bq/edit/VfxDocument.h"

#include <algorithm>

namespace bq::edit
{

namespace
{

QuestJson* questIn(QuestJson& j, const std::string& id)
{
    if (!j.is_object() || !j.contains("quests") || !j["quests"].is_array()) return nullptr;
    for (auto& q : j["quests"])
        if (q.is_object() && q.value("id", std::string()) == id) return &q;
    return nullptr;
}

} // namespace

QuestJson newQuestJson(const std::string& id)
{
    // "find_the_cat" -> "Find The Cat"
    std::string title;
    bool upper = true;
    for (char ch : id)
    {
        if (ch == '_' || ch == '-' || ch == '.')
        {
            title += ' ';
            upper = true;
            continue;
        }
        title += upper && ch >= 'a' && ch <= 'z' ? static_cast<char>(ch - 'a' + 'A') : ch;
        upper = false;
    }
    QuestJson q = QuestJson::object();
    q["id"] = id;
    q["name"] = title;
    q["giver"] = {{"npc", "town_guard"}};
    q["turn_in"] = {{"npc", "town_guard"}};
    q["text"] = "";
    q["objectives"] = QuestJson::array({QuestJson{{"kill", "wolf"}, {"count", 3}}});
    q["rewards"] = {{"xp", 50}};
    return q;
}

void QuestDocument::newFile()
{
    QuestJson j = QuestJson::object();
    j["quests"] = QuestJson::array({newQuestJson("new_quest")});
    reset(std::move(j));
}

bool QuestDocument::load(std::string_view text, std::string* error)
{
    auto j = QuestJson::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object())
    {
        if (error) *error = "not a JSON object";
        return false;
    }
    if (!j.contains("quests")) j["quests"] = QuestJson::array();
    if (!j["quests"].is_array())
    {
        if (error) *error = "\"quests\" isn't a list";
        return false;
    }
    reset(std::move(j));
    return true;
}

std::string QuestDocument::save() const
{
    const auto& j = state();
    std::string out = "{\n";
    size_t i = 0;
    for (const auto& [k, v] : j.items())
    {
        out += "  " + QuestJson(k).dump() + ": ";
        if (k == "chains" && v.is_array() && !v.empty())
        { // one chain per line
            out += "[\n";
            for (size_t ci = 0; ci < v.size(); ++ci) out += "    " + vfxInline(v[ci]) + (ci + 1 < v.size() ? ",\n" : "\n");
            out += "  ]";
        }
        else if (k == "quests" && v.is_array() && !v.empty())
        {
            out += "[\n";
            for (size_t qi = 0; qi < v.size(); ++qi)
            {
                const auto& q = v[qi];
                if (!q.is_object())
                {
                    out += "    " + vfxInline(q);
                }
                else
                {
                    out += "    {\n";
                    size_t n = 0;
                    for (const auto& [qk, qv] : q.items())
                    {
                        out += "      " + QuestJson(qk).dump() + ": ";
                        if (qk == "objectives" && qv.is_array() && !qv.empty())
                        {
                            out += "[\n";
                            for (size_t oi = 0; oi < qv.size(); ++oi) out += "        " + vfxInline(qv[oi]) + (oi + 1 < qv.size() ? ",\n" : "\n");
                            out += "      ]";
                        }
                        else out += vfxInline(qv);
                        out += ++n < q.size() ? ",\n" : "\n";
                    }
                    out += "    }";
                }
                out += qi + 1 < v.size() ? ",\n" : "\n";
            }
            out += "  ]";
        }
        else out += vfxInline(v);
        out += ++i < j.size() ? ",\n" : "\n";
    }
    return out + "}\n";
}

std::vector<std::string> QuestDocument::questIds() const
{
    std::vector<std::string> out;
    const auto& j = state();
    if (j.is_object() && j.contains("quests") && j["quests"].is_array())
        for (const auto& q : j["quests"])
            if (q.is_object() && q.contains("id") && q["id"].is_string()) out.push_back(q["id"].get<std::string>());
    return out;
}

const QuestJson* QuestDocument::quest(const std::string& id) const
{
    const auto& j = state();
    if (!j.is_object() || !j.contains("quests") || !j["quests"].is_array()) return nullptr;
    for (const auto& q : j["quests"])
        if (q.is_object() && q.value("id", std::string()) == id) return &q;
    return nullptr;
}

bool QuestDocument::addQuest(const std::string& id)
{
    if (id.empty() || quest(id)) return false;
    edit("Add quest " + id)["quests"].push_back(newQuestJson(id));
    return true;
}

bool QuestDocument::duplicateQuest(const std::string& from, const std::string& to)
{
    const QuestJson* src = quest(from);
    if (!src || to.empty() || quest(to)) return false;
    QuestJson copy = *src;
    copy["id"] = to;
    auto& list = edit("Duplicate " + from)["quests"];
    size_t at = 0;
    for (size_t i = 0; i < list.size(); ++i)
        if (list[i].is_object() && list[i].value("id", std::string()) == from) at = i + 1;
    list.insert(list.begin() + static_cast<std::ptrdiff_t>(at), std::move(copy));
    return true;
}

bool QuestDocument::renameQuest(const std::string& from, const std::string& to)
{
    if (from == to || to.empty() || !quest(from) || quest(to)) return false;
    auto& j = edit("Rename " + from);
    questIn(j, from)->operator[]("id") = to;
    for (auto& q : j["quests"])
        if (q.is_object() && q.contains("requires") && q["requires"].is_array())
            for (auto& r : q["requires"])
                if (r == from) r = to;
    if (j.contains("chains") && j["chains"].is_array())
        for (auto& c : j["chains"])
            if (c.is_object() && c.contains("quests") && c["quests"].is_array())
                for (auto& qid : c["quests"])
                    if (qid == from) qid = to;
    return true;
}

bool QuestDocument::removeQuest(const std::string& id)
{
    if (!quest(id)) return false;
    auto& list = edit("Delete " + id)["quests"];
    for (size_t i = 0; i < list.size(); ++i)
        if (list[i].is_object() && list[i].value("id", std::string()) == id)
        {
            list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
            break;
        }
    return true;
}

bool QuestDocument::moveQuest(const std::string& id, int delta)
{
    const auto ids = questIds();
    const auto it = std::find(ids.begin(), ids.end(), id);
    if (it == ids.end()) return false;
    const auto& list = state()["quests"];
    size_t at = 0;
    for (size_t i = 0; i < list.size(); ++i)
        if (list[i].is_object() && list[i].value("id", std::string()) == id) at = i;
    const long to = static_cast<long>(at) + delta;
    if (to < 0 || to >= static_cast<long>(list.size())) return false;
    auto& l = edit("Move " + id)["quests"];
    std::swap(l[at], l[static_cast<size_t>(to)]);
    return true;
}

bool QuestDocument::set(const std::string& id, const std::string& key, const QuestJson& value, u64 mergeKey)
{
    const QuestJson* q = quest(id);
    if (!q || key == "id") return false;
    const auto it = q->find(key);
    const bool has = it != q->end();
    if (value.is_null() ? !has : (has && *it == value)) return false;
    QuestJson& target = *questIn(edit("Set " + key, mergeKey), id);
    if (value.is_null()) target.erase(key);
    else target[key] = value;
    return true;
}

QuestJson QuestDocument::chains() const
{
    const auto& j = state();
    if (j.is_object() && j.contains("chains") && j["chains"].is_array()) return j["chains"];
    return QuestJson::array();
}

bool QuestDocument::setChains(const QuestJson& chains, u64 mergeKey)
{
    const bool remove = !chains.is_array() || chains.empty();
    const auto& j = state();
    const bool has = j.contains("chains");
    if (remove ? !has : (has && j["chains"] == chains)) return false;
    auto& target = edit("Edit chains", mergeKey);
    if (remove) target.erase("chains");
    else target["chains"] = chains;
    return true;
}

bool QuestDocument::validate(const std::vector<QuestDef>& others, const ItemDatabase* items, const CombatDatabase* combat, const BlockRegistry* blocks,
    std::vector<std::string>& errors, QuestDatabase* out, const StampLibrary* stamps, const TownDatabase* towns, const FactionDatabase* factions) const
{
    QuestDatabase db;
    const size_t before = errors.size();
    db.parse(state().dump(), "this file", errors);
    if (errors.size() > before) return false;
    for (const auto& q : others) db.add(q);
    db.validate(items, combat, blocks, errors, stamps, towns);
    if (factions) db.validateFactions(*factions, errors);
    if (errors.size() > before) return false;
    if (items) db.orderGearParts(*items);
    if (out) *out = std::move(db);
    return true;
}

} // namespace bq::edit
