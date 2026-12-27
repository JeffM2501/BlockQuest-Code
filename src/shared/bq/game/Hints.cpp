#include "bq/game/Hints.h"

#include "bq/game/KeyBinds.h"
#include "bq/quest/Quests.h"
#include "bq/vfs/Vfs.h"

#include <nlohmann/json.hpp>

#include <algorithm>

namespace bq
{

namespace
{

constexpr HintOn kAll[] = {HintOn::Quest, HintOn::Start, HintOn::LevelUp, HintOn::LowHealth, HintOn::Died, HintOn::BagFull};
constexpr size_t kMaxText = 240; // it has to fit the panel

bool lasting(HintOn o) { return o == HintOn::Quest || o == HintOn::Start; }

} // namespace

const char* nameOf(HintOn o)
{
    switch (o)
    {
        case HintOn::Quest: return "quest";
        case HintOn::Start: return "start";
        case HintOn::LevelUp: return "level_up";
        case HintOn::LowHealth: return "low_health";
        case HintOn::Died: return "died";
        case HintOn::BagFull: return "bag_full";
    }
    return "";
}

void HintDatabase::parse(std::string_view text, const std::string& source, std::vector<std::string>& errors)
{
    const auto err = [&](const std::string& e)
    { errors.push_back(source + ": " + e); };
    const auto j = nlohmann::json::parse(text, nullptr, false);
    if (!j.is_object() || !j.contains("hints") || !j["hints"].is_array()) return err("expected {\"hints\": [...]}");
    try
    {
        for (const auto& d : j["hints"])
        {
            HintDef h;
            h.id = d.value("id", std::string());
            h.text = d.value("text", std::string());
            h.quest = d.value("quest", std::string());
            h.seconds = d.value("seconds", h.seconds);
            const std::string on = d.value("on", std::string());
            if (h.id.empty() || h.id.size() > 64) err("a hint needs an id of 1..64 characters");
            else if (find(h.id)) err("hint " + h.id + ": defined twice");
            else if (h.text.empty() || h.text.size() > kMaxText) err("hint " + h.id + ": text must be 1.." + std::to_string(kMaxText) + " characters");
            else if (h.quest.empty() == on.empty()) err("hint " + h.id + ": needs one of \"quest\" and \"on\"");
            else if (!(h.seconds >= 3.0 && h.seconds <= 120.0)) err("hint " + h.id + ": seconds must be 3..120");
            else
            {
                if (!on.empty())
                {
                    const auto it = std::find_if(std::begin(kAll) + 1, std::end(kAll), [&](HintOn o)
                    { return on == nameOf(o); });
                    if (it == std::end(kAll))
                    {
                        err("hint " + h.id + ": unknown \"on\": '" + on + "'");
                        continue;
                    }
                    h.on = *it;
                }
                m_hints.push_back(std::move(h));
            }
        }
    }
    catch (const nlohmann::json::exception& e)
    {
        err(e.what());
    }
}

void HintDatabase::validate(const QuestDatabase& quests, std::vector<std::string>& errors) const
{
    for (const auto& h : m_hints)
    {
        if (h.on == HintOn::Quest && !quests.find(h.quest)) errors.push_back("hint " + h.id + ": unknown quest '" + h.quest + "'");
        for (size_t at = h.text.find("{key:"); at != std::string::npos; at = h.text.find("{key:", at + 1))
        {
            const size_t end = h.text.find('}', at);
            const std::string key = end == std::string::npos ? std::string() : h.text.substr(at + 5, end - at - 5);
            if (!findKeyAction(key)) errors.push_back("hint " + h.id + ": no key action '" + key + "'");
        }
    }
}

bool HintDatabase::load(const vfs::Vfs& vfs, const QuestDatabase& quests, std::string* error)
{
    std::vector<std::string> errors;
    for (const auto& path : vfs.list("assets:/data/hints", ".json"))
        if (const auto text = vfs.readText(path)) parse(*text, path, errors);
        else errors.push_back(path + ": can't be read");
    validate(quests, errors);
    if (errors.empty()) return true;
    if (error) *error = errors.front();
    return false;
}

const HintDef* HintDatabase::find(std::string_view id) const
{
    const auto it = std::find_if(m_hints.begin(), m_hints.end(), [&](const HintDef& h)
    { return h.id == id; });
    return it == m_hints.end() ? nullptr : &*it;
}

const HintDef* HintDatabase::forQuest(std::string_view quest) const
{
    const auto it = std::find_if(m_hints.begin(), m_hints.end(), [&](const HintDef& h)
    { return h.on == HintOn::Quest && h.quest == quest; });
    return it == m_hints.end() ? nullptr : &*it;
}

void HintTracker::done(const std::string& id)
{
    if (!id.empty() && m_seen.insert(id).second) m_changed = true;
}

void HintTracker::happened(HintOn on)
{
    if (std::find(m_happened.begin(), m_happened.end(), on) == m_happened.end()) m_happened.push_back(on);
}

const HintDef* HintTracker::update(double now, const QuestLog& log, const QuestDatabase& quests, const Inventory* bag)
{
    if (!m_db) return nullptr;
    const auto holds = [&](const HintDef& h)
    {
        if (h.on == HintOn::Start) return log.active.empty() && log.done.empty();
        const ActiveQuest* a = log.find(h.quest);
        const QuestDef* q = quests.find(h.quest);
        return a && q && !log.objectivesMet(*q, *a, bag);
    };

    // The one that lasts: followed once what it waited for is over.
    if (const HintDef* h = m_db->find(m_lasting); !h || !holds(*h))
    {
        done(m_lasting);
        m_lasting.clear();
        for (const auto& o : m_db->hints())
            if (lasting(o.on) && !m_seen.contains(o.id) && holds(o))
            {
                m_lasting = o.id;
                break;
            }
    }
    // One that just happened goes over it for a while, the next after it.
    if (!m_passing.empty() && now >= m_until)
    {
        done(m_passing);
        m_passing.clear();
    }
    while (m_passing.empty() && !m_happened.empty())
    {
        const HintOn on = m_happened.front();
        m_happened.erase(m_happened.begin());
        for (const auto& o : m_db->hints())
            if (o.on == on && !m_seen.contains(o.id))
            {
                m_passing = o.id;
                m_until = now + o.seconds;
                break;
            }
    }
    return m_db->find(!m_passing.empty() ? m_passing : m_lasting);
}

void HintTracker::dismiss()
{
    std::string& showing = !m_passing.empty() ? m_passing : m_lasting;
    done(showing);
    showing.clear();
}

void HintTracker::leave()
{
    m_lasting.clear();
    m_passing.clear();
    m_happened.clear();
}

} // namespace bq
