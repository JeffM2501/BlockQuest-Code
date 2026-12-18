// GameServer: npc dialogue trees (Stage 11 milestone 8; docs/DIALOGUE.md). Talking to an npc
// that has a dialogue opens it on the first start node whose condition holds; the client gets
// one node at a time (DialogueState) with only the choices whose conditions hold, and answers
// with DialogueChoose. The server checks the choice again, runs its actions and moves on.
#include "bq/sim/GameServer.h"

#include "bq/core/Log.h"
#include "bq/worldgen/TownLife.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cctype>
#include <format>

namespace bq::sim
{

namespace
{

constexpr float kDialogueKeep = 8.0f; // walking farther away ends the conversation (as the quest dialog)

// "Villager" -> "a villager", "Innkeeper" -> "an innkeeper".
std::string someone(const std::string& name)
{
    std::string s = name;
    for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    const bool vowel = !s.empty() && std::string_view("aeiou").find(s[0]) != std::string_view::npos;
    return (vowel ? "an " : "a ") + s;
}

net::ActionResult fail(const net::PlayerAction& a, std::string msg) { return {a.requestId, false, std::move(msg)}; }
net::ActionResult done(const net::PlayerAction& a, std::string msg = {}) { return {a.requestId, true, std::move(msg)}; }

} // namespace

DialogueContext GameServer::dialogueContext(const Player& p) const
{
    DialogueContext ctx;
    ctx.level = p.level;
    ctx.cls = p.cls;
    ctx.log = &p.quests.log;
    ctx.quests = &m_content.quests;
    ctx.bag = &p.inv;
    ctx.factions = &m_content.factions;
    ctx.standing = [this, &p](std::string_view f)
    { return standing(p, f); };
    ctx.hour = hourOfDay();
    return ctx;
}

bool GameServer::openDialogue(Player& p, net::NetId npc, const CreatureDef& def)
{
    const DialogueDef* d = m_content.dialogue.forNpc(def.id);
    if (!d) return false;
    const DialogueNode* n = d->opening(dialogueContext(p));
    if (!n) return false;
    p.dialogue = {true, npc, d->id, n->id};
    sendDialogue(p);
    return true;
}

void GameServer::sendDialogue(Player& p)
{
    const DialogueDef* d = m_content.dialogue.find(p.dialogue.dialogue);
    const DialogueNode* n = d ? d->node(p.dialogue.node) : nullptr;
    const Creature* cr = m_reg.try_get<Creature>(entityOf(p.dialogue.npc));
    if (!n || !cr || !cr->def)
    {
        closeDialogue(p);
        return;
    }
    net::DialogueState m;
    m.entity = p.dialogue.npc;
    m.speaker = cr->def->name;
    m.text = dialogueText(n->text, p.name);
    const DialogueContext ctx = dialogueContext(p);
    for (size_t i = 0; i < n->choices.size() && i < net::kMaxDialogueAnswers; ++i)
        if (n->choices[i].when.holds(ctx)) m.choices.push_back({static_cast<u8>(i), dialogueText(n->choices[i].text, p.name)});
    if (m.choices.empty()) m.choices.push_back({static_cast<u8>(net::kMaxDialogueAnswers - 1), "Goodbye."}); // never a dead end
    m_host.send(p.clientId, net::Channel::Control, net::encode(m), true);
}

void GameServer::closeDialogue(Player& p)
{
    if (!p.dialogue.open) return;
    p.dialogue = {};
    m_host.send(p.clientId, net::Channel::Control, net::encode(net::DialogueState{}), true);
}

bool GameServer::dialogueInRange(const Player& p) const
{
    const entt::entity e = entityOf(p.dialogue.npc);
    if (e == entt::null || !m_reg.valid(e)) return false;
    const Combatant* c = m_reg.try_get<Combatant>(e);
    const Creature* cr = m_reg.try_get<Creature>(e);
    if (!c || !cr || !cr->def || !c->alive()) return false;
    const DialogueDef* d = m_content.dialogue.find(p.dialogue.dialogue);
    if (!d || std::find(d->npcs.begin(), d->npcs.end(), cr->def->id) == d->npcs.end()) return false; // the id was reused
    return c->realm == p.realm && glm::length(c->position - p.sim.state.position) <= kDialogueKeep;
}

net::ActionResult GameServer::runDialogueChoose(Player& p, const net::PlayerAction& a)
{
    const auto npc = static_cast<net::NetId>(a.intAt(0));
    const int index = a.intAt(1, -1);
    auto& dlg = p.dialogue;
    if (!dlg.open || dlg.npc != npc) return fail(a, "You're not talking to them");
    if (!dialogueInRange(p))
    {
        closeDialogue(p);
        return fail(a, "Too far away");
    }
    const DialogueDef* d = m_content.dialogue.find(dlg.dialogue);
    const DialogueNode* n = d ? d->node(dlg.node) : nullptr;
    if (!n) return fail(a, "You're not talking to them");
    if (index == static_cast<int>(net::kMaxDialogueAnswers) - 1 && index >= static_cast<int>(n->choices.size()))
    {
        closeDialogue(p); // the "Goodbye." sendDialogue adds to a node with nothing to say
        return done(a);
    }
    if (index < 0 || index >= static_cast<int>(n->choices.size())) return fail(a, "You can't say that");
    const DialogueChoice& choice = n->choices[static_cast<size_t>(index)];
    if (!choice.when.holds(dialogueContext(p))) return fail(a, "You can't say that");

    const std::string dialogueId = dlg.dialogue, nodeId = dlg.node;
    const Creature* cr = m_reg.try_get<Creature>(entityOf(npc));
    const std::string creature = cr && cr->def ? cr->def->id : std::string();
    std::string said; // a message from an action (an accepted quest, a refusal)
    bool ok = true;
    for (const DialogueAction& act : choice.actions)
        switch (act.kind)
        {
            case DialogueActionKind::Services:
            case DialogueActionKind::Shop:
            {
                closeDialogue(p);
                net::PlayerAction open = a;
                open.kind = act.kind == DialogueActionKind::Shop ? net::ActionKind::VendorOpen : net::ActionKind::Talk;
                open.ints = {static_cast<i32>(npc)};
                if (act.kind == DialogueActionKind::Shop && !m_vendors.contains(npc)) return fail(a, "They have nothing to sell");
                const net::ActionResult r = act.kind == DialogueActionKind::Shop ? runEconomyAction(p, open) : talkServices(p, open, npc);
                return {a.requestId, r.ok, r.message};
            }
            case DialogueActionKind::AcceptQuest:
            {
                const QuestDef* q = m_content.quests.find(act.arg);
                if (!q) break;
                std::string why = p.quests.log.offerBlocker(*q, p.level);
                if (why.empty()) why = standingBlocker(p, q->requiresFaction, q->requiresTier);
                if (!why.empty())
                {
                    said = why;
                    ok = false;
                    break;
                }
                acceptQuest(p, *q);
                said = "Quest accepted: " + q->name;
                break;
            }
            case DialogueActionKind::Charter: // Stage 12: the company charter form
            {
                closeDialogue(p);
                const std::string why = openCharter(p, npc);
                return why.empty() ? done(a) : fail(a, why);
            }
            case DialogueActionKind::Hall: // Stage 12 milestone 9: the Hall Clerk's ledger
            {
                closeDialogue(p);
                const std::string why = openHall(p, npc);
                return why.empty() ? done(a) : fail(a, why);
            }
            case DialogueActionKind::Respec: // Stage 14 milestone 2: the talents, with resets here
            {
                closeDialogue(p);
                p.respecNpc = npc;
                p.characterSent = false;
                return done(a);
            }
            case DialogueActionKind::Script:
                m_events.emit(GameEvent::OnDialogueAction, {{"player", static_cast<double>(p.id)}, {"npc", static_cast<double>(npc)}, {"creature", creature}, {"dialogue", dialogueId}, {"node", nodeId}, {"key", act.arg}});
                break;
        }
    if (!ok)
    {
        sendDialogue(p); // stay on this node
        return fail(a, said);
    }
    if (!choice.next.empty())
    {
        dlg.node = choice.next;
        sendDialogue(p);
    }
    else closeDialogue(p);
    return done(a, said);
}

// ---- rumors (milestone 9) ----------------------------------------------------------------------

u8 GameServer::rumorPlacesAt(u32 realm, glm::vec3 pos, std::string* who) const
{
    const float range = static_cast<float>(m_content.config.rumors.range);
    u8 places = 0;
    float best = range + 1.0f;
    auto near = [&](glm::vec3 at, u8 place, const std::string& speaker)
    {
        const float d = glm::length(glm::vec2(at.x - pos.x, at.z - pos.z));
        if (d > range || std::abs(at.y - pos.y) > 6.0f) return;
        places |= place;
        if (who && d < best)
        {
            best = d;
            *who = speaker;
        }
    };
    // Merchants (any vendor) and walking townsfolk (not guards).
    for (auto [e, c, cr] : m_reg.view<Combatant, Creature>().each())
    {
        if (c.realm != realm || !c.alive() || !cr.def) continue;
        const net::NetId id = c.id;
        if (m_vendors.contains(id)) near(c.position, kRumorMarket, someone(cr.def->name));
        else if (cr.folk && !cr.def->guard && !c.guard) near(c.position, kRumorTownsfolk, someone(cr.def->name));
    }
    // Taverns: each living town's night spot (by its inn).
    if (realm == kOverworld)
        for (const auto& [_, life] : m_townLife)
            if (life && !life->empty() && life->nightSpot < life->nodes.size()) near(life->nodes[life->nightSpot].pos, kRumorTavern, "someone at the tavern");
    return places;
}

void GameServer::tickRumors(Player& p, double now)
{
    const RumorDatabase& db = m_content.rumors;
    if (db.empty() || now < p.rumorCheckAt) return;
    p.rumorCheckAt = now + 1.0;
    if (now < p.rumorReadyAt) return;
    const Combatant* c = combatantOf(p.id);
    if (!c || !c->alive() || p.quests.log.heard.size() >= kMaxRumorsHeard) return;
    std::string who;
    const u8 places = rumorPlacesAt(p.realm, p.sim.state.position, &who);
    if (places == 0) return;
    const auto can = db.hearable(dialogueContext(p), places, p.quests.log.heard);
    if (can.empty()) return;
    const RumorDef& r = *can[rollCount(0, static_cast<u32>(can.size()) - 1)];
    p.quests.log.hear(r.id);
    p.quests.dirty = true;
    p.rumorReadyAt = now + m_content.config.rumors.cooldownSeconds;
    saveCharacter(p);
    message(p, std::format("You overhear {}: \"{}\"", who, dialogueText(r.text, p.name)));
    if (!r.leadText.empty()) message(p, "New lead: " + r.leadText + " (quest log, J)");
    m_events.emit(GameEvent::OnRumorHeard, {{"player", static_cast<double>(p.id)}, {"rumor", r.id}});
}

} // namespace bq::sim
