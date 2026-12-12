// GameServer: gathering and crafting skills (Stage 10; docs/SKILLS.md). Harvesting a node and
// crafting give XP in the skill the node, recipe, part material, upgrade or rune names
// (skills.json, blocks and recipes). Levels follow from the XP curve; going up a level says so.
// The client gets every skill at join and the changed ones after; character_skills saves them.
// Known recipes (milestone 9): basic recipes are known to all, the rest are learned by using a
// recipe scroll (an item with `teaches`); character_recipes saves them, RecipeState sends them.
#include "bq/sim/GameServer.h"

#include <algorithm>
#include <format>

namespace bq::sim
{

std::string GameServer::skillGate(const Player& p, const std::string& skill, int minLevel) const
{
    const SkillDef* def = m_content.skills.find(skill);
    if (!m_cfg.skillGates || !def || minLevel <= 1) return {};
    if (p.skills.set.level(m_content.skills, skill) >= minLevel) return {};
    return std::format("Needs {} {}", def->name, minLevel);
}

int GameServer::skillAbove(const Player& p, const std::string& skill, int minLevel) const
{
    if (!m_content.skills.find(skill)) return 0;
    return std::max(0, p.skills.set.level(m_content.skills, skill) - std::max(1, minLevel));
}

bool GameServer::rollPerk(double chance)
{
    if (chance <= 0.0) return false;
    const double r = m_cfg.perkRoll ? *m_cfg.perkRoll : static_cast<double>(rollCount(0, 9999)) / 10000.0;
    return r < chance;
}

void GameServer::awardSkill(Player& p, const std::string& skill, u32 xp, int minLevel)
{
    const SkillDatabase& db = m_content.skills;
    const SkillDef* def = db.find(skill);
    if (!def) return;
    xp = db.scaledXp(xp, p.skills.set.level(db, skill), minLevel);
    if (xp == 0) return;
    const u64 before = p.skills.set.xp(skill);
    const int level = p.skills.set.add(db, skill, xp);
    if (p.skills.set.xp(skill) == before) return; // at the cap
    if (std::find(p.skills.changed.begin(), p.skills.changed.end(), skill) == p.skills.changed.end()) p.skills.changed.push_back(skill);
    p.saveDirty = true;
    if (level) message(p, std::format("Your {} is now level {}", def->name, level));
    m_events.emit(GameEvent::OnSkillXp, {{"player", static_cast<double>(p.id)}, {"skill", skill}, {"xp", static_cast<double>(xp)}, {"level", static_cast<double>(p.skills.set.level(db, skill))}});
}

bool GameServer::learnRecipe(Player& p, const std::string& recipe)
{
    const RecipeDef* r = m_content.items.recipe(recipe);
    if (!r || r->basic || !p.recipes.learned.insert(r->id).second) return false;
    p.recipes.added.push_back(r->id);
    p.saveDirty = true;
    message(p, "You learned to make " + r->name);
    m_events.emit(GameEvent::OnRecipeLearned, {{"player", static_cast<double>(p.id)}, {"recipe", r->id}});
    return true;
}

std::optional<net::ActionResult> GameServer::useRecipeScroll(Player& p, const net::PlayerAction& a)
{
    const int slot = a.intAt(0, -1);
    const auto* st = Inventory::isBag(slot) ? std::get_if<ItemStack>(&p.inv.at(slot)) : nullptr;
    const StackItemDef* d = st ? m_content.items.item(st->item) : nullptr;
    if (!d || d->teaches.empty()) return std::nullopt;
    const RecipeDef* r = m_content.items.recipe(d->teaches);
    if (!r) return net::ActionResult{a.requestId, false, "This recipe makes nothing"};
    if (knowsRecipe(p, *r)) return net::ActionResult{a.requestId, false, "You already know how to make " + r->name};
    const std::string item = st->item;
    if (!p.inv.take(item, {}, 1)) return net::ActionResult{a.requestId, false, "Nothing to use"};
    learnRecipe(p, r->id);
    return net::ActionResult{a.requestId, true, "Learned: " + r->name};
}

void GameServer::tickSkills()
{
    for (auto& [_, p] : m_players)
    {
        auto& rb = p.recipes; // learned recipes go along with the skills
        if (!rb.sent || !rb.added.empty())
        {
            net::RecipeState m;
            m.full = !rb.sent;
            if (m.full)
                m.recipes.assign(rb.learned.begin(), rb.learned.end());
            else
                m.recipes = rb.added;
            m_host.send(p.clientId, net::Channel::Control, net::encode(m), true);
            rb.sent = true;
            rb.added.clear();
        }
    }
    for (auto& [_, p] : m_players)
    {
        auto& sp = p.skills;
        if (sp.sent && sp.changed.empty()) continue;
        net::SkillState m;
        m.full = !sp.sent;
        auto entry = [&](const std::string& id)
        { m.skills.push_back({id, static_cast<u32>(std::min<u64>(sp.set.xp(id), 0xFFFFFFFFull))}); };
        if (m.full)
            for (const auto& kv : sp.set.all()) entry(kv.first);
        else
            for (const auto& id : sp.changed) entry(id);
        if (m.skills.size() > net::kMaxSkills) m.skills.resize(net::kMaxSkills);
        m_host.send(p.clientId, net::Channel::Control, net::encode(m), true);
        sp.sent = true;
        sp.changed.clear();
    }
}

} // namespace bq::sim
