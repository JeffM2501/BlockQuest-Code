// The character window's Talents tab (Stage 14 milestone 2; docs/CLASSES_AND_ABILITIES.md#talents):
// points from talent_from, spent in the tree of the chosen tier 2 class, branch by branch and row by
// row, and, at a Guildmaster (or on a Dev server), resets for gold.
#include "ClientApp.h"

#include "bq/script/ScriptHost.h"
#include "ui/UiHelpers.h"

#include <algorithm>
#include <format>

namespace bq::client
{

void ClientApp::buildTalentsTab(ui::Node& body)
{
    const CombatDatabase& cdb = m_content.combat;
    std::string key = "talents";
    if (m_game.character)
    {
        const auto& ch = *m_game.character;
        key += std::format("|{}:{}:{}:{}:{}:{}", ch.cls, ch.spec, ch.level, ch.flags, ch.respecs, ch.gold);
        for (const auto& t : ch.talents) key += std::format(",{}:{}", t.talent, t.rank);
    }
    if (!uih::changed(body, key)) return;
    if (!m_game.character)
    {
        body.add(uih::label("Waiting for the server...", "small"));
        return;
    }
    const auto& ch = *m_game.character;
    const auto& prog = cdb.progression();
    const ClassDef* cls = cdb.classByHash(ch.cls);
    const ClassDef* spec = cdb.classByHash(ch.spec);
    const auto line = cls && spec ? cdb.lineage(cls->id, spec->id) : std::vector<const ClassDef*>{};
    const std::string tier2 = line.empty() ? std::string() : line.front()->id;
    const TalentTree* tree = tier2.empty() ? nullptr : cdb.talentTree(tier2);

    // What the server says is learned, by id (it sends hashes).
    TalentRanks learned;
    for (const auto& t : ch.talents)
        for (const auto& tr : cdb.talentTrees())
            for (const auto& b : tr.branches)
                for (const auto& d : b.talents)
                    if (ItemDatabase::hashId(d.id) == t.talent) learned[d.id] = t.rank;

    const int points = prog.talentPoints(ch.level);
    const int spent = CombatDatabase::talentSpent(learned);
    if (!cls) body.add(uih::label("Choose a class first.", "small"));
    else if (line.empty())
        body.add(uih::wrapped(std::format("Talents come with your path: choose one at level {}, then you get a talent point at level {} and every level after.", prog.specLevel, prog.talentFrom), 500, "small"));
    else if (!tree)
        body.add(uih::wrapped(std::format("{} has no talents yet.", line.front()->name), 500, "small"));
    else
    {
        body.add(uih::label(std::format("{} talents  -  {} of {} points spent", line.front()->name, spent, points), "heading"));
        body.add(uih::wrapped(std::format("A point at level {} and every level after. A branch's next row opens after {} points in it.", prog.talentFrom, prog.talentRowPoints), 500, "small"));
        for (const auto& b : tree->branches)
        {
            const int inBranch = CombatDatabase::branchSpent(b, learned);
            body.add(uih::label(std::format("{}  ({} points){}", b.name, inBranch, b.exclusive.empty() ? std::string() : "  -  only one of these branches"), "bold"));
            std::vector<const TalentDef*> talents;
            for (const auto& d : b.talents) talents.push_back(&d);
            std::stable_sort(talents.begin(), talents.end(), [](const TalentDef* x, const TalentDef* y)
            { return x->row < y->row; });
            for (const TalentDef* d : talents)
            {
                const auto it = learned.find(d->id);
                const int rank = it == learned.end() ? 0 : it->second;
                const std::string why = cdb.talentBlocker(tier2, learned, ch.level, d->id);
                auto row = uih::row(10);
                auto learn = uih::button(rank >= d->ranks ? "Learned" : "Learn", [this, id = d->id]
                {
                    sendAction(net::ActionKind::TalentLearn, {}, {id});
                });
                learn->size = {80, 28};
                learn->enabled = why.empty();
                learn->tooltip = why;
                row->add(std::move(learn));
                auto name = uih::label(std::format("{}  {}/{}", d->name, rank, d->ranks), rank > 0 ? "bold" : "small", rank > 0 ? 0xE8C860FF : 0);
                name->size.x = 190;
                // Stage 14 milestone 11: a keystone (a scripted talent) says so, and its script's tooltip lines show on hover.
                if (!d->script.empty() && m_uiScripts)
                {
                    std::string tip;
                    for (const auto& tipLine : m_uiScripts->callHookStrings(d->script, "tooltip", {{"rank", static_cast<double>(rank)}}))
                        tip += (tip.empty() ? "" : "\n") + tipLine;
                    name->tooltip = tip;
                }
                row->add(std::move(name));
                row->add(uih::wrapped(std::format("Row {}. {}{}", d->row, d->script.empty() ? "" : "Keystone: ", d->description), 300, "small"));
                body.add(std::move(row));
            }
        }
    }

    // Resets: at a Guildmaster (the dialogue's "rethink my training"), or anywhere on a Dev server.
    if (cls && (ch.flags & net::kCharCanRespec))
    {
        body.add(uih::label("Rethink your training", "heading"));
        const auto& rc = m_content.config.classes;
        if (ch.respecs > 0)
            body.add(uih::wrapped(std::format("You've reset {} time{} lately: each costs twice the last until a day after the first.", ch.respecs, ch.respecs == 1 ? "" : "s"), 500, "small"));
        static constexpr const char* kWhat[] = {"Reset talents", "Reset talents and specialization", "Reset path, specialization and talents"};
        for (int what = 0; what < 3; ++what)
        {
            const u64 cost = rc.respecCost(what, ch.level, ch.respecs);
            const bool applies = what == 0 ? spent > 0 : what == 1 ? line.size() >= 2 :
                                                                     !line.empty();
            auto b = uih::button(std::format("{} ({} gold)", kWhat[what], cost), [this, what, cost]
            {
                sendAction(net::ActionKind::TalentReset, {what, static_cast<i32>(std::min<u64>(cost, 2000000000))}, {});
            });
            b->size = {360, 30};
            b->enabled = applies && ch.gold >= cost;
            b->tooltip = !applies ? std::string("Nothing to reset") : ch.gold < cost ? std::format("You have {} gold", ch.gold) :
                                                                                       std::string();
            body.add(std::move(b));
        }
    }
}

} // namespace bq::client
