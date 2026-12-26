// Quests in the game UI (docs/QUESTS.md): the dialog an NPC, block, item or kill opens (quest),
// the quest log (J, quests) and the tracker down the right of the screen (quest_tracker). The
// server sends ids and progress; names, text, objectives and rewards come from the same quest
// definitions the server loaded.
#include "ClientApp.h"

#include "ui/UiHelpers.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>

#include <SDL3/SDL.h>

namespace bq::client
{

namespace
{

constexpr ui::Color kInk = 0x3A2A18FF;      // text on parchment
constexpr ui::Color kInkDone = 0x2E6B2EFF;  // a finished objective on parchment
constexpr ui::Color kInkFaint = 0x6B5A44FF;
constexpr ui::Color kGold = 0xF2D27AFF;
constexpr ui::Color kDone = 0x8FD18FFF;     // a finished objective on dark panels
constexpr size_t kTrackerMax = 5;

std::string titleOf(std::string_view id)
{
    std::string s(id);
    for (char& c : s)
        if (c == '_') c = ' ';
    if (!s.empty()) s[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));
    return s;
}

// "4:05", "1:02:00" (Stage 11: a timed quest's clock).
std::string clockText(double seconds)
{
    const int s = static_cast<int>(std::ceil(std::max(0.0, seconds)));
    if (s >= 3600) return std::format("{}:{:02}:{:02}", s / 3600, s / 60 % 60, s % 60);
    return std::format("{}:{:02}", s / 60, s % 60);
}

} // namespace

char ClientApp::questMark(const std::string& creature) const
{
    const QuestDatabase& db = m_content.quests;
    if (db.empty()) return 0;
    const QuestLog& log = m_game.quests;
    const CreatureDef* def = m_content.combat.creature(creature);
    const std::string org = def ? def->org : std::string(); // Stage 11: its organization's quests too
    for (const QuestDef* q : db.turnedInAt(QuestSourceKind::Npc, creature, org))
        if (const ActiveQuest* a = log.find(q->id); a && log.objectivesMet(*q, *a, &m_game.inv)) return '?';
    const int level = m_game.character ? m_game.character->level : 1;
    auto standingOk = [&](const QuestDef& q) // Stage 11: a quest that needs a tier with a faction
    {
        if (q.requiresFaction.empty()) return true;
        auto it = m_game.reputation.find(q.requiresFaction);
        return m_content.factions.reaches(it == m_game.reputation.end() ? 0 : it->second, q.requiresTier);
    };
    for (const QuestDef* q : db.givenBy(QuestSourceKind::Npc, creature, org))
        if (log.offerBlocker(*q, level).empty() && standingOk(*q)) return '!';
    return 0;
}

void ClientApp::bindQuestUi()
{
    if (ui::Node* r = m_ui.screen("quest"))
    {
        auto close = [this]
        { m_game.questOffer.reset(); };
        if (ui::Node* b = r->find("quest.close")) b->onClick = close;
        if (ui::Node* b = r->find("quest.decline")) b->onClick = close;
        // Accepting or handing in takes that quest off the dialog; the last one closes it.
        auto answered = [this]
        {
            auto& o = m_game.questOffer;
            if (!o) return;
            std::erase_if(o->entries, [&](const net::QuestOffer::Entry& e)
            { return e.quest == m_game.questPick; });
            if (o->entries.empty() && !o->shop && !o->bind) o.reset();
            else if (!o->entries.empty()) m_game.questPick = o->entries.front().quest;
            m_game.questReward = -1;
        };
        if (ui::Node* b = r->find("quest.accept")) b->onClick = [this, answered]
        {
            sendAction(net::ActionKind::QuestAccept, {}, {m_game.questPick});
            answered();
        };
        if (ui::Node* b = r->find("quest.complete")) b->onClick = [this, answered]
        {
            // Stage 11: the choose_one reward picked (the button waits for a pick).
            const QuestDef* q = m_content.quests.find(m_game.questPick);
            if (q && !q->reward.chooseOne.empty())
            {
                if (m_game.questReward < 0) return;
                sendAction(net::ActionKind::QuestComplete, {m_game.questReward}, {m_game.questPick});
            }
            else sendAction(net::ActionKind::QuestComplete, {}, {m_game.questPick});
            answered();
        };
        if (ui::Node* b = r->find("quest.trade")) b->onClick = [this]
        {
            if (!m_game.questOffer) return;
            sendAction(net::ActionKind::VendorOpen, {static_cast<i32>(m_game.questOffer->entity)});
            m_game.questOffer.reset();
        };
        // Stage 10: innkeepers and priests set where you come back after dying.
        if (ui::Node* b = r->find("quest.bind")) b->onClick = [this]
        {
            if (!m_game.questOffer) return;
            sendAction(net::ActionKind::Bind, {static_cast<i32>(m_game.questOffer->entity)});
            m_game.questOffer.reset();
        };
        // Stage 11: priests heal and cure; the dialog stays open (the server sends the new wait).
        if (ui::Node* b = r->find("quest.heal")) b->onClick = [this]
        {
            if (!m_game.questOffer) return;
            sendAction(net::ActionKind::PriestHeal, {static_cast<i32>(m_game.questOffer->entity)});
        };
        // Stage 11: Artificers make rolled gear for a voucher (ui/ArtificerUi.cpp).
        if (ui::Node* b = r->find("quest.commission")) b->onClick = [this]
        {
            if (!m_game.questOffer) return;
            m_game.commission = GameplayState::Commission{m_game.questOffer->entity, m_game.questOffer->name, -1, {}};
            m_game.questOffer.reset();
        };
        // Stage 10: Caravan Masters take you to towns you've visited.
        if (ui::Node* b = r->find("quest.travel")) b->onClick = [this]
        {
            if (!m_game.questOffer) return;
            sendAction(net::ActionKind::CaravanOpen, {static_cast<i32>(m_game.questOffer->entity)});
            m_game.questOffer.reset();
        };
        for (const char* id : {"quest.body", "quest.choices"})
            if (ui::Node* n = r->find(id)) n->userText.clear();
    }
    if (ui::Node* r = m_ui.screen("quests"))
    {
        if (ui::Node* b = r->find("quests.close")) b->onClick = [this]
        { m_game.showQuests = false; };
        if (ui::Node* b = r->find("quests.track")) b->onClick = [this]
        {
            if (m_game.questSel.empty()) return;
            if (m_game.trackedQuest == m_game.questSel) m_game.trackedQuest.clear();
            else m_game.trackedQuest = m_game.questSel;
            saveUiLayout();
        };
        if (ui::Node* b = r->find("quests.abandon")) b->onClick = [this]
        {
            if (m_game.questSel.empty()) return;
            if (m_game.trackedQuest == m_game.questSel)
            {
                m_game.trackedQuest.clear();
                saveUiLayout();
            }
            sendAction(net::ActionKind::QuestAbandon, {}, {m_game.questSel});
            m_game.questSel.clear();
        };
        for (const char* id : {"quests.list", "quests.detail"})
            if (ui::Node* n = r->find(id)) n->userText.clear();
    }
    if (ui::Node* r = m_ui.screen("quest_tracker"))
        if (ui::Node* l = r->find("qt.list")) l->userText.clear();
    // Stage 11: npc dialogue (docs/DIALOGUE.md). Closing only hides it; the server ends the
    // conversation when you walk off or talk to someone else.
    if (ui::Node* r = m_ui.screen("dialogue"))
    {
        if (ui::Node* b = r->find("dialogue.close")) b->onClick = [this]
        { m_game.dialogue.reset(); };
        for (const char* id : {"dialogue.body", "dialogue.choices"})
            if (ui::Node* n = r->find(id)) n->userText.clear();
    }
    m_uiCache.questDialogKey.clear();
}

void ClientApp::updateQuestUi()
{
    auto& g = m_game;
    const QuestDatabase& db = m_content.quests;
    const QuestLog& log = g.quests;
    auto sourceName = [&](const QuestSource& s) -> std::string
    {
        if (s.kind == QuestSourceKind::Npc || s.kind == QuestSourceKind::Creature)
            if (const CreatureDef* c = m_content.combat.creature(s.id)) return c->name;
        if (s.kind == QuestSourceKind::Item) return m_content.items.displayName(s.id);
        if (s.kind == QuestSourceKind::Org) // Stage 11: "a member of the Temple"
            if (const FactionDef* f = m_content.factions.find(s.id))
                return "a member of " + (f->name.starts_with("The ") ? "the " + f->name.substr(4) : "the " + f->name);
        return titleOf(s.id);
    };
    auto rewardText = [&](const QuestDef& q)
    { return bq::rewardText(q.reward, m_content.items, ",  ", &m_content.factions); };
    // What a log signature needs to notice: progress, and what the bag holds for collect objectives.
    auto collectCounts = [&]
    {
        std::string s;
        for (const auto& a : log.active)
            if (const QuestDef* q = db.find(a.id))
                for (const auto& o : q->objectives)
                    if (o.kind == ObjectiveKind::Collect) s += std::to_string(g.inv.count(o.target)) + ",";
        return s;
    };
    // Stage 11: seconds left on a timed quest (counting down from when the log arrived; 0 = none).
    auto timeLeft = [&](const ActiveQuest& a)
    { return a.timeLeft > 0 ? std::max(0.0, a.timeLeft - (m_frameTime - g.questsAt)) : 0.0; };
    auto clocks = [&]
    {
        std::string s;
        for (const auto& a : log.active)
            if (a.timeLeft > 0) s += std::to_string(static_cast<int>(std::ceil(timeLeft(a)))) + ",";
        return s;
    };
    // Stage 11: "Chapter 2 of 4: The Guard's Watch" ("" if it's no chapter of a chain).
    auto chapterText = [&](const QuestDef& q) -> std::string
    {
        size_t chapter = 0;
        const QuestChain* c = db.chainOf(q.id, &chapter);
        return c ? std::format("Chapter {} of {}: {}", chapter, c->quests.size(), c->name) : std::string();
    };
    // Clear tracked quest if it's no longer in the active log.
    if (!g.trackedQuest.empty() && !log.find(g.trackedQuest)) g.trackedQuest.clear();
    const std::string logSig = log.toJson() + collectCounts() + clocks() + "|T:" + g.trackedQuest + "|K:" + std::to_string(m_keysVersion);
    // One objective line: "Kill Wolf   2 / 4".
    auto objectiveRows = [&](ui::Node& into, const QuestDef& q, const ActiveQuest* a, ui::Color ink, ui::Color inkDone, float width)
    {
        for (size_t i = 0; i < q.objectives.size(); ++i)
        {
            const QuestObjective& o = q.objectives[i];
            const u32 have = a ? log.count(q, *a, i, &g.inv) : 0;
            const bool met = a && have >= o.count;
            auto row = uih::row(8);
            auto text = uih::wrapped((met ? "+ " : "- ") + objectiveText(o, &m_content.items, &m_content.combat), width - 70.0f);
            text->color = met ? inkDone : ink;
            row->add(std::move(text));
            if (o.count > 1 || a)
            {
                auto n = uih::label(a ? std::format("{} / {}", have, o.count) : std::format("x {}", o.count), "bold", met ? inkDone : ink);
                row->add(std::move(n));
            }
            into.add(std::move(row));
        }
    };

    // ---- npc dialogue (Stage 11) ----
    m_ui.show("dialogue", g.dialogue.has_value());
    if (g.dialogue)
        if (ui::Node* r = m_ui.screen("dialogue"))
        {
            const net::DialogueState& d = *g.dialogue;
            if (ui::Node* n = r->find("dialogue.speaker")) n->text = d.speaker;
            std::string key = std::to_string(d.entity) + "|" + d.text;
            for (const auto& c : d.choices) key += "|" + std::to_string(c.index) + c.text;
            if (ui::Node* body = r->find("dialogue.body"); body && uih::changed(*body, key))
            {
                auto text = uih::wrapped(d.text, 460.0f);
                text->color = kInk;
                body->add(std::move(text));
            }
            if (ui::Node* choices = r->find("dialogue.choices"); choices && uih::changed(*choices, key))
            {
                int n = 0;
                for (const auto& c : d.choices)
                {
                    auto b = uih::button(std::format("{}.  {}", ++n, c.text), [this, entity = d.entity, index = c.index]
                    { sendAction(net::ActionKind::DialogueChoose, {static_cast<i32>(entity), static_cast<i32>(index)}); },
                        "tab");
                    b->textAlign = ui::Align::Start;
                    b->size.x = 460.0f;
                    choices->add(std::move(b));
                }
            }
        }

    // ---- the dialog ----
    m_ui.show("quest", g.questOffer.has_value());
    if (g.questOffer)
        if (ui::Node* r = m_ui.screen("quest"))
        {
            const net::QuestOffer& o = *g.questOffer;
            const net::QuestOffer::Entry* pick = nullptr;
            for (const auto& e : o.entries)
                if (e.quest == g.questPick) pick = &e;
            if (!pick && !o.entries.empty()) pick = &o.entries.front();
            if (pick) g.questPick = pick->quest;
            const QuestDef* q = pick ? db.find(pick->quest) : nullptr;
            if (ui::Node* n = r->find("quest.giver")) n->text = o.name;
            if (ui::Node* b = r->find("quest.accept")) b->visible = q && pick->state == net::QuestOfferState::Offer;
            if (q && (g.questReward >= static_cast<int>(q->reward.chooseOne.size()))) g.questReward = -1;
            if (ui::Node* b = r->find("quest.complete"))
            {
                b->visible = q && pick->state == net::QuestOfferState::TurnIn;
                b->enabled = q && (q->reward.chooseOne.empty() || g.questReward >= 0); // Stage 11: pick a reward first
            }
            if (ui::Node* b = r->find("quest.trade")) b->visible = o.shop;
            if (ui::Node* b = r->find("quest.bind")) b->visible = o.bind;
            if (ui::Node* b = r->find("quest.travel")) b->visible = o.caravan;
            if (ui::Node* b = r->find("quest.commission")) b->visible = o.artificer;
            if (ui::Node* b = r->find("quest.heal"))
            {
                b->visible = o.heals;
                const double wait = o.healReadyIn - (static_cast<double>(SDL_GetTicks()) / 1000.0 - g.questOfferAt);
                b->enabled = wait <= 0.0;
                b->text = wait <= 0.0 ? std::string("Heal") : std::format("Heal ({}s)", static_cast<int>(std::ceil(wait)));
            }
            std::string key = g.questPick + "|" + logSig + "|" + o.boundTo + "|" + std::to_string(g.questReward);
            for (const auto& e : o.entries) key += "|" + e.quest + std::to_string(static_cast<int>(e.state));
            if (ui::Node* choices = r->find("quest.choices"))
            {
                choices->visible = o.entries.size() > 1;
                if (uih::changed(*choices, key))
                    for (const auto& e : o.entries)
                    {
                        const QuestDef* eq = db.find(e.quest);
                        const char* mark = e.state == net::QuestOfferState::Offer ? "!  " : e.state == net::QuestOfferState::TurnIn ? "?  " :
                                                                                                                                      "...  ";
                        auto b = uih::button(mark + (eq ? eq->name : e.quest), [this, id = e.quest]
                        {
                            m_game.questPick = id;
                            m_game.questReward = -1;
                        }, e.quest == g.questPick ? "tab_active" : "tab");
                        b->textAlign = ui::Align::Start;
                        b->size.x = 460.0f;
                        choices->add(std::move(b));
                    }
            }
            if (ui::Node* body = r->find("quest.body"); body && !q && o.caravan && !o.bind && uih::changed(*body, key))
            { // Nothing to hand out: just the caravans.
                auto text = uih::wrapped("The caravans leave every hour for any town you've been to. The fare goes by the distance.", 460.0f);
                text->color = kInk;
                body->add(std::move(text));
            }
            if (ui::Node* body = r->find("quest.body"); body && !q && o.bind && uih::changed(*body, key))
            { // Nothing to hand out: just the binding.
                auto text = uih::wrapped("Rest here and you will wake here: after a death you come back to this place, not the world spawn.", 460.0f);
                text->color = kInk;
                body->add(std::move(text));
                auto now = uih::wrapped(o.boundTo.empty() ? std::string("You aren't bound anywhere yet.") : "You are bound to " + o.boundTo + ".", 460.0f, "small");
                now->color = kInkFaint;
                body->add(std::move(now));
            }
            if (ui::Node* body = r->find("quest.body"); body && q && uih::changed(*body, key))
            {
                const ActiveQuest* a = log.find(q->id);
                body->add(uih::label(q->name, "heading", kInk));
                if (const std::string ch = chapterText(*q); !ch.empty()) // Stage 11
                {
                    auto t = uih::wrapped(ch, 460.0f, "small");
                    t->color = kInkFaint;
                    body->add(std::move(t));
                }
                std::string said = q->text;
                if (pick->state == net::QuestOfferState::TurnIn && !q->completeText.empty()) said = q->completeText;
                if (pick->state == net::QuestOfferState::InProgress)
                    said = q->progressText.empty() ? "How goes it? Come back when it's done." : q->progressText;
                auto text = uih::wrapped(said, 460.0f);
                text->color = kInk;
                body->add(std::move(text));
                if (!q->objectives.empty())
                {
                    body->add(uih::label("Objectives", "bold", kInk));
                    objectiveRows(*body, *q, a, kInk, kInkDone, 460.0f);
                }
                if (q->turnIn && pick->state == net::QuestOfferState::Offer && !q->turnIn->is(q->giver.kind, q->giver.id))
                {
                    auto where = uih::wrapped("Hand it in to: " + sourceName(*q->turnIn), 460.0f, "small");
                    where->color = kInkFaint;
                    body->add(std::move(where));
                }
                if (q->bounty && pick->state == net::QuestOfferState::Offer) // Stage 11 bounty boards
                {
                    auto t = uih::wrapped("Bounty contract: you can do each contract once a day; the board posts new ones every day.", 460.0f, "small");
                    t->color = kInkFaint;
                    body->add(std::move(t));
                }
                if (q->timeLimit > 0) // Stage 11
                {
                    const std::string clock = a ? "Time left: " + clockText(timeLeft(*a)) : "Time limit: " + clockText(q->timeLimit);
                    auto t = uih::wrapped(clock, 460.0f, "small");
                    t->color = kInkFaint;
                    body->add(std::move(t));
                }
                const bool choosing = pick->state == net::QuestOfferState::TurnIn && !q->reward.chooseOne.empty();
                QuestReward fixed = q->reward;
                if (choosing) fixed.chooseOne.clear(); // the options are buttons below
                if (const std::string rw = bq::rewardText(fixed, m_content.items, ",  ", &m_content.factions); !rw.empty())
                {
                    body->add(uih::label("Rewards", "bold", kInk));
                    auto t = uih::wrapped(rw, 460.0f);
                    t->color = kInk;
                    body->add(std::move(t));
                }
                if (choosing) // Stage 11: pick one, then Complete
                {
                    body->add(uih::label("Choose one", "bold", kInk));
                    for (size_t i = 0; i < q->reward.chooseOne.size(); ++i)
                    {
                        auto b = uih::button(bq::rewardText(q->reward.chooseOne[i], m_content.items), [this, i]
                        { m_game.questReward = static_cast<int>(i); },
                            g.questReward == static_cast<int>(i) ? "tab_active" : "tab");
                        b->textAlign = ui::Align::Start;
                        b->size.x = 460.0f;
                        body->add(std::move(b));
                    }
                }
            }
        }

    // ---- the log (J) ----
    m_ui.show("quests", g.showQuests);
    if (g.showQuests)
        if (ui::Node* r = m_ui.screen("quests"))
        {
            if (g.questSel.empty() && !log.active.empty()) g.questSel = !g.trackedQuest.empty() ? g.trackedQuest : log.active.front().id;
            if (ui::Node* n = r->find("quests.count")) n->text = std::format("{} / {}", log.active.size(), QuestLog::kMaxActive);
            if (ui::Node* b = r->find("quests.track"))
            {
                b->enabled = !g.questSel.empty();
                b->text = (!g.questSel.empty() && g.trackedQuest == g.questSel) ? "Untrack" : "Track";
            }
            if (ui::Node* b = r->find("quests.abandon")) b->enabled = !g.questSel.empty();
            const std::string key = g.questSel + "|" + logSig;
            if (ui::Node* list = r->find("quests.list"); list && uih::changed(*list, key))
            {
                if (log.active.empty())
                {
                    auto none = uih::wrapped("No quests yet. Look for a ! over the heads of townsfolk, and read any letters you find.", 220.0f, "muted");
                    list->add(std::move(none));
                }
                for (const auto& a : log.active)
                {
                    const QuestDef* q = db.find(a.id);
                    if (!q) continue;
                    const bool met = log.objectivesMet(*q, a, &g.inv);
                    const bool tracked = a.id == g.trackedQuest;
                    const std::string clock = a.timeLeft > 0 ? "  (" + clockText(timeLeft(a)) + ")" : std::string(); // Stage 11
                    auto b = uih::button((tracked ? "* " : "") + std::string(met ? "+ " : "") + q->name + clock, [this, id = a.id]
                    { m_game.questSel = id; },
                        a.id == g.questSel ? "tab_active" : "tab");
                    b->textAlign = ui::Align::Start;
                    b->size.x = 226.0f;
                    if (met) b->color = kDone;
                    list->add(std::move(b));
                }
                // Stage 11: chains under way or finished: how far along each is.
                bool chainHeader = false;
                for (const QuestChain& c : db.chains())
                {
                    size_t doneCount = 0;
                    bool started = false;
                    for (const auto& id : c.quests)
                    {
                        doneCount += log.isDone(id) ? 1 : 0;
                        started |= log.isDone(id) || log.find(id);
                    }
                    if (!started) continue;
                    if (!chainHeader)
                    {
                        list->add(uih::label("Chains", "bold"));
                        chainHeader = true;
                    }
                    const std::string state = doneCount == c.quests.size() ? std::string("complete") : std::format("chapter {} of {}", doneCount + 1, c.quests.size());
                    list->add(uih::wrapped("- " + c.name + ": " + state, 220.0f, "small"));
                }
                // Stage 11: leads from rumors overheard in town, until their quests are taken.
                bool header = false;
                for (const auto& id : log.heard)
                    if (const RumorDef* rd = m_content.rumors.find(id); rd && RumorDatabase::leadOpen(*rd, log))
                    {
                        if (!header)
                        {
                            list->add(uih::label("Leads", "bold"));
                            header = true;
                        }
                        list->add(uih::wrapped("- " + rd->leadText, 220.0f, "small"));
                    }
            }
            if (ui::Node* detail = r->find("quests.detail"); detail && uih::changed(*detail, key))
            {
                const ActiveQuest* a = log.find(g.questSel);
                const QuestDef* q = a ? db.find(a->id) : nullptr;
                if (q)
                {
                    detail->add(uih::label(q->name, "heading", kGold));
                    if (a->id == g.trackedQuest) detail->add(uih::label("Tracked on minimap and world map", "small", 0x5CC8F2FFu));
                    if (const std::string ch = chapterText(*q); !ch.empty()) detail->add(uih::wrapped(ch, 396.0f, "small")); // Stage 11
                    detail->add(uih::wrapped(q->text, 396.0f, "muted"));
                    if (a->timeLeft > 0) detail->add(uih::label("Time left: " + clockText(timeLeft(*a)), "bold", kGold));
                    if (!q->objectives.empty())
                    {
                        detail->add(uih::label("Objectives", "bold"));
                        objectiveRows(*detail, *q, a, 0, kDone, 396.0f);
                    }
                    const bool met = log.objectivesMet(*q, *a, &g.inv);
                    std::string next = q->turnIn ? (met ? "Ready: hand it in to " : "Hand it in to ") + sourceName(*q->turnIn) : "Completes when the objectives are met";
                    if (q->turnIn && q->turnInMode == TurnInMode::GiverOnly)
                        next += " (original giver only)";
                    detail->add(uih::wrapped(next, 396.0f, "small"));
                    if (const std::string rw = rewardText(*q); !rw.empty())
                    {
                        detail->add(uih::label("Rewards", "bold"));
                        detail->add(uih::wrapped(rw, 396.0f));
                    }
                }
            }
        }

    // ---- the tracker ----
    if (ui::Node* r = m_ui.screen("quest_tracker"))
    {
        m_ui.show("quest_tracker", true);
        if (ui::Node* panel = r->find("qt")) panel->visible = !log.active.empty() && !g.showQuests;
        if (ui::Node* list = r->find("qt.list"); list && uih::changed(*list, logSig))
        {
            if (!g.trackedQuest.empty())
            {
                if (const ActiveQuest* a = log.find(g.trackedQuest))
                    if (const QuestDef* q = db.find(a->id))
                    {
                        list->add(uih::label(q->name + (a->timeLeft > 0 ? "  " + clockText(timeLeft(*a)) : std::string()), "bold", kGold));
                        const bool met = log.objectivesMet(*q, *a, &g.inv);
                        if (met && q->turnIn)
                        {
                            list->add(uih::label("  Return to " + sourceName(*q->turnIn), "small", kDone));
                        }
                        else
                        {
                            for (size_t i = 0; i < q->objectives.size(); ++i)
                            {
                                const QuestObjective& o = q->objectives[i];
                                const u32 have = log.count(*q, *a, i, &g.inv);
                                const std::string line = std::format("  {} / {}  {}", have, o.count, objectiveText(o, &m_content.items, &m_content.combat));
                                list->add(uih::label(line, "small", have >= o.count ? kDone : 0));
                            }
                        }
                    }
            }
            else
            {
                size_t shown = 0;
                for (const auto& a : log.active)
                {
                    const QuestDef* q = db.find(a.id);
                    if (!q || shown++ >= kTrackerMax) continue;
                    list->add(uih::label(q->name + (a.timeLeft > 0 ? "  " + clockText(timeLeft(a)) : std::string()), "bold", kGold));
                    const bool met = log.objectivesMet(*q, a, &g.inv);
                    if (met && q->turnIn)
                    {
                        list->add(uih::label("  Return to " + sourceName(*q->turnIn), "small", kDone));
                        continue;
                    }
                    for (size_t i = 0; i < q->objectives.size(); ++i)
                    {
                        const QuestObjective& o = q->objectives[i];
                        const u32 have = log.count(*q, a, i, &g.inv);
                        const std::string line = std::format("  {} / {}  {}", have, o.count, objectiveText(o, &m_content.items, &m_content.combat));
                        list->add(uih::label(line, "small", have >= o.count ? kDone : 0));
                    }
                }
                if (log.active.size() > kTrackerMax) list->add(uih::label(std::format("  and {} more", log.active.size() - kTrackerMax) + keyText(" ({key:quests})"), "small"));
            }
        }
    }
}

} // namespace bq::client
