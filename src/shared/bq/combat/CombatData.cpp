#include "bq/combat/CombatData.h"

#include "bq/schema/Definitions.h"
#include "bq/vfs/Vfs.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <format>
#include <set>

namespace bq
{

using json = nlohmann::json;

namespace
{

StatMap stats(const json& j, const char* key)
{
    StatMap out;
    if (j.contains(key) && j[key].is_object())
        for (const auto& [k, v] : j[key].items())
            if (v.is_number()) out[k] = v.get<double>();
    return out;
}

u32 color(const json& j, const char* key, u32 def)
{
    if (!j.contains(key)) return def;
    if (j[key].is_string()) return parseColor(j[key].get<std::string>()).value_or(def);
    return j[key].get<u32>();
}

std::vector<std::string> strings(const json& j, const char* key)
{
    std::vector<std::string> out;
    if (j.contains(key) && j[key].is_array())
        for (const auto& s : j[key]) out.push_back(s.get<std::string>());
    return out;
}

glm::vec3 vec3(const json& j, const char* key, glm::vec3 def)
{
    if (!j.contains(key) || !j[key].is_array() || j[key].size() != 3) return def;
    return {j[key][0].get<float>(), j[key][1].get<float>(), j[key][2].get<float>()};
}

std::optional<ResourceKind> resourceKind(std::string_view s)
{
    if (s.empty() || s == "none") return ResourceKind::None;
    if (s == "stamina") return ResourceKind::Stamina;
    if (s == "mana") return ResourceKind::Mana;
    return std::nullopt;
}

std::optional<DamageType> damageType(std::string_view s)
{
    if (s.empty() || s == "physical") return DamageType::Physical;
    if (s == "magic") return DamageType::Magic;
    return std::nullopt;
}

std::optional<TargetFilter> targetFilter(std::string_view s)
{
    if (s.empty() || s == "enemy") return TargetFilter::Enemy;
    if (s == "ally") return TargetFilter::Ally;
    if (s == "self") return TargetFilter::Self;
    return std::nullopt;
}

template <class T>
const T* findById(const std::vector<T>& v, std::string_view id)
{
    for (const auto& x : v)
        if (x.id == id) return &x;
    return nullptr;
}

template <class T>
const T* byHash(const std::vector<T>& v, const std::unordered_map<u32, size_t>& m, u32 h)
{
    auto it = m.find(h);
    return it == m.end() ? nullptr : &v[it->second];
}

} // namespace

std::optional<AbilityKind> abilityKindFromString(std::string_view s)
{
    if (s == "melee_arc") return AbilityKind::MeleeArc;
    if (s == "projectile") return AbilityKind::Projectile;
    if (s == "ground_aoe") return AbilityKind::GroundAoe;
    if (s == "self") return AbilityKind::Self;
    if (s == "targeted") return AbilityKind::Targeted;
    if (s == "dash") return AbilityKind::Dash;
    if (s == "self_aoe") return AbilityKind::SelfAoe;
    return std::nullopt;
}

const char* nameOf(AbilityKind k)
{
    switch (k)
    {
        case AbilityKind::MeleeArc: return "melee_arc";
        case AbilityKind::Projectile: return "projectile";
        case AbilityKind::GroundAoe: return "ground_aoe";
        case AbilityKind::Self: return "self";
        case AbilityKind::Targeted: return "targeted";
        case AbilityKind::Dash: return "dash";
        case AbilityKind::SelfAoe: return "self_aoe";
    }
    return "?";
}

u32 ProgressionDef::xpFor(int level) const
{
    if (level < 1 || level >= levelCap) return 0;
    const size_t i = static_cast<size_t>(level - 1);
    return i < xpToNext.size() ? xpToNext[i] : 0;
}

void CombatDatabase::parse(std::string_view text, const std::string& src, std::vector<std::string>& errors)
{
    auto j = json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object())
    {
        errors.push_back(src + ": invalid JSON");
        return;
    }
    auto err = [&](const std::string& what)
    { errors.push_back(src + ": " + what); };
    try
    {
        if (j.contains("progression"))
        {
            const auto& p = j["progression"];
            m_progression.levelCap = p.value("level_cap", m_progression.levelCap);
            m_progression.specLevel = p.value("spec_level", m_progression.specLevel);
            m_progression.spec2Level = p.value("spec2_level", m_progression.spec2Level);
            m_progression.talentFrom = p.value("talent_from", m_progression.talentFrom);
            m_progression.talentEvery = p.value("talent_every", m_progression.talentEvery);
            m_progression.talentRowPoints = p.value("talent_row_points", m_progression.talentRowPoints);
            m_progression.globalCooldown = p.value("global_cooldown", m_progression.globalCooldown);
            m_progression.xpToNext.clear();
            for (const auto& x : p.value("xp_to_next", json::array())) m_progression.xpToNext.push_back(x.get<u32>());
        }
        for (const auto& c : j.value("classes", json::array()))
        {
            ClassDef d;
            d.id = c.at("id").get<std::string>();
            d.name = c.value("name", d.id);
            d.description = c.value("description", std::string());
            d.tier = c.value("tier", 1);
            d.parent = c.value("parent", std::string());
            d.unlockLevel = c.value("unlock_level", 1);
            d.kit = c.value("kit", std::string());
            const auto res = resourceKind(c.value("resource", std::string("stamina")));
            if (!res)
            {
                err("class " + d.id + ": resource must be stamina, mana or none");
                continue;
            }
            d.resource = *res;
            d.color = color(c, "color", d.color);
            d.baseStats = stats(c, "stats");
            d.perLevel = stats(c, "per_level");
            for (const auto& g : c.value("abilities", json::array()))
                d.abilities.push_back({g.value("level", 1), g.at("ability").get<std::string>()});
            m_classes.push_back(std::move(d));
        }
        for (const auto& k : j.value("kits", json::array())) // Stage 14: shared by classes naming it
        {
            ClassDef d;
            d.id = k.at("id").get<std::string>();
            d.name = k.value("name", d.id);
            d.description = k.value("description", std::string());
            d.tier = 0;
            d.baseStats = stats(k, "stats");
            d.perLevel = stats(k, "per_level");
            for (const auto& g : k.value("abilities", json::array()))
                d.abilities.push_back({g.value("level", 1), g.at("ability").get<std::string>()});
            m_kits.push_back(std::move(d));
        }
        for (const auto& t : j.value("talent_trees", json::array())) // Stage 14 milestone 2
        {
            TalentTree tree;
            tree.cls = t.at("class").get<std::string>();
            for (const auto& b : t.value("branches", json::array()))
            {
                TalentBranch br;
                br.id = b.at("id").get<std::string>();
                br.name = b.value("name", br.id);
                br.exclusive = b.value("exclusive", std::string());
                for (const auto& x : b.value("talents", json::array()))
                {
                    TalentDef d;
                    d.id = x.at("id").get<std::string>();
                    d.name = x.value("name", d.id);
                    d.description = x.value("description", std::string());
                    d.row = x.value("row", 1);
                    d.ranks = x.value("ranks", 1);
                    d.stats = stats(x, "stats");
                    d.ability = x.value("ability", std::string());
                    d.cost = x.value("cost", 0.0);
                    d.cooldown = x.value("cooldown", 0.0);
                    d.power = x.value("power", 0.0);
                    d.grants = x.value("grants", std::string());
                    d.script = x.value("script", std::string());
                    br.talents.push_back(std::move(d));
                }
                tree.branches.push_back(std::move(br));
            }
            m_talentTrees.push_back(std::move(tree));
        }
        for (const auto& s : j.value("statuses", json::array()))
        {
            StatusDef d;
            d.id = s.at("id").get<std::string>();
            d.name = s.value("name", d.id);
            d.description = s.value("description", std::string());
            d.harmful = s.value("harmful", true);
            d.duration = s.value("duration", d.duration);
            d.flat = stats(s, "flat");
            d.percent = stats(s, "percent");
            d.tickInterval = s.value("tick_interval", 0.0);
            d.tickPower = s.value("tick_power", 0.0);
            d.tickCoeff = s.value("tick_coeff", 0.0);
            const auto tt = damageType(s.value("tick_type", std::string("magic")));
            if (!tt)
            {
                err("status " + d.id + ": tick_type must be physical or magic");
                continue;
            }
            d.tickType = *tt;
            d.tickHeals = s.value("tick_heals", false);
            const std::string stacking = s.value("stacking", std::string("refresh"));
            if (stacking == "refresh") d.stacking = StatusDef::Stacking::Refresh;
            else if (stacking == "stack") d.stacking = StatusDef::Stacking::Stack;
            else if (stacking == "per_caster") d.stacking = StatusDef::Stacking::PerCaster;
            else
            {
                err("status " + d.id + ": stacking must be refresh, stack or per_caster");
                continue;
            }
            d.maxStacks = s.value("max_stacks", 1);
            d.stun = s.value("stun", false);
            d.root = s.value("root", false);
            d.silence = s.value("silence", false);
            d.taunt = s.value("taunt", false);
            d.invulnerable = s.value("invulnerable", false);
            d.hidden = s.value("hidden", false);
            if (auto mj = s.find("mount"); mj != s.end() && mj->is_object()) // Stage 15
            {
                MountLook m;
                m.model = mj->value("model", m.model);
                m.color = color(*mj, "color", m.color);
                m.saddle = mj->value("saddle", m.saddle);
                m.scale = mj->value("scale", m.scale);
                if (d.harmful || m.model.empty() || m.saddle < 0.2f || m.saddle > 4.0f || m.scale < 0.2f || m.scale > 5.0f)
                {
                    err("status " + d.id + ": a mount is not harmful, names a model, saddle 0.2..4, scale 0.2..5");
                    continue;
                }
                d.mount = std::move(m);
            }
            if (d.hidden && d.harmful)
            {
                err("status " + d.id + ": hidden must not be harmful");
                continue;
            }
            d.absorb = s.value("absorb", 0.0);
            d.absorbCoeff = s.value("absorb_coeff", 0.0);
            d.reflect = std::clamp(s.value("reflect", 0.0), 0.0, 2.0);
            d.color = color(s, "color", d.color);
            d.script = s.value("script", std::string());
            if (d.mount) d.duration = kMountStatusSeconds; // Stage 15: riding lasts until you get off
            else if (d.duration <= 0.0 || d.duration > 600.0)
            {
                err("status " + d.id + ": duration must be 0..600 s");
                continue;
            }
            if (d.tickInterval < 0.0 || (d.tickInterval > 0.0 && d.tickInterval < 0.25))
            {
                err("status " + d.id + ": tick_interval must be 0 or >= 0.25 s");
                continue;
            }
            if (d.maxStacks < 1 || d.maxStacks > 20)
            {
                err("status " + d.id + ": max_stacks must be 1..20");
                continue;
            }
            m_statuses.push_back(std::move(d));
        }
        for (const auto& a : j.value("abilities", json::array()))
        {
            AbilityDef d;
            d.id = a.at("id").get<std::string>();
            d.name = a.value("name", d.id);
            d.description = a.value("description", std::string());
            const auto kind = abilityKindFromString(a.value("kind", std::string()));
            if (!kind)
            {
                err("ability " + d.id + ": unknown kind '" + a.value("kind", std::string()) + "'");
                continue;
            }
            d.kind = *kind;
            const auto tf = targetFilter(a.value("targets", std::string(d.kind == AbilityKind::Self ? "self" : "enemy")));
            if (!tf)
            {
                err("ability " + d.id + ": targets must be enemy, ally or self");
                continue;
            }
            d.targets = *tf;
            const auto res = resourceKind(a.value("resource", std::string()));
            if (!res)
            {
                err("ability " + d.id + ": resource must be stamina, mana or none");
                continue;
            }
            d.resource = *res;
            d.cost = a.value("cost", 0.0);
            d.cooldown = a.value("cooldown", 0.0);
            d.globalCooldown = a.value("global_cooldown", true);
            d.castTime = a.value("cast_time", 0.0);
            d.icon = a.value("icon", std::string());
            d.channel = a.value("channel", 0.0);
            d.tickInterval = a.value("tick_interval", d.tickInterval);
            d.range = a.value("range", d.range);
            d.arcDegrees = a.value("arc", d.arcDegrees);
            d.radius = a.value("radius", 0.0);
            d.delay = a.value("delay", 0.0);
            d.speed = a.value("speed", d.speed);
            d.gravity = a.value("gravity", 0.0);
            d.dashDistance = a.value("dash_distance", 0.0);
            d.power = a.value("power", 0.0);
            d.coeff = a.value("coeff", 0.0);
            const auto dt = damageType(a.value("damage_type", std::string()));
            if (!dt)
            {
                err("ability " + d.id + ": damage_type must be physical or magic");
                continue;
            }
            d.damageType = *dt;
            d.heals = a.value("heals", false);
            d.threat = a.value("threat", 1.0);
            d.statuses = strings(a, "statuses");
            d.selfStatuses = strings(a, "self_statuses");
            d.weapon = a.value("weapon", std::string());
            d.script = a.value("script", std::string());
            d.color = color(a, "color", d.color);
            d.anim = a.value("anim", std::string());
            d.effect = a.value("effect", std::string());
            d.breakOnDamage = a.value("breaks_on_damage", false);
            if (!d.effect.empty() && (d.effect != "recall" || d.kind != AbilityKind::Self))
            {
                err("ability " + d.id + ": effect must be \"recall\", on a self ability");
                continue;
            }
            if (d.cost < 0 || d.cooldown < 0 || d.castTime < 0 || d.channel < 0 || d.range <= 0 || d.range > 60)
            {
                err("ability " + d.id + ": cost, cooldown and cast times must be >= 0 and range 0..60 m");
                continue;
            }
            if (d.channel > 0 && d.tickInterval < 0.2)
            {
                err("ability " + d.id + ": channel tick_interval must be >= 0.2 s");
                continue;
            }
            if ((d.kind == AbilityKind::GroundAoe || d.kind == AbilityKind::SelfAoe) && d.radius <= 0)
            {
                err("ability " + d.id + ": an area ability needs a radius");
                continue;
            }
            if (d.kind == AbilityKind::Projectile && (d.speed < 5 || d.speed > 120))
            {
                err("ability " + d.id + ": projectile speed must be 5..120 m/s");
                continue;
            }
            if (d.kind == AbilityKind::Dash && (d.dashDistance <= 0 || d.dashDistance > 15))
            {
                err("ability " + d.id + ": dash_distance must be 0..15 m");
                continue;
            }
            m_abilities.push_back(std::move(d));
        }
        for (const auto& c : j.value("creatures", json::array()))
        {
            CreatureDef d;
            d.id = c.at("id").get<std::string>();
            d.name = c.value("name", d.id);
            d.dummy = c.value("dummy", false);
            d.npc = c.value("npc", false);
            d.faction = c.value("faction", std::string());
            d.binds = c.value("binds", false);
            if (d.binds && !d.npc) err("creature " + d.id + ": binds needs npc");
            d.heals = c.value("heals", false);
            if (d.heals && !d.npc) err("creature " + d.id + ": heals needs npc");
            d.caravan = c.value("caravan", false);
            if (d.caravan && !d.npc) err("creature " + d.id + ": caravan needs npc");
            d.artificer = c.value("artificer", false);
            if (d.artificer && !d.npc) err("creature " + d.id + ": artificer needs npc");
            d.org = c.value("org", std::string());
            if (!d.org.empty() && !d.npc) err("creature " + d.id + ": org needs npc");
            d.alert = c.value("alert", false);
            d.guard = c.value("guard", false);
            if (d.guard && !d.npc) err("creature " + d.id + ": guard needs npc");
            d.passive = c.value("passive", false);
            if (d.passive && (d.npc || d.dummy)) err("creature " + d.id + ": passive can't be an npc or a dummy");
            d.health = c.value("health", d.health);
            d.armor = c.value("armor", 0.0);
            d.ward = c.value("ward", 0.0);
            d.level = c.value("level", 1);
            d.damage = c.value("damage", d.damage);
            d.attackRange = c.value("attack_range", d.attackRange);
            d.attackArc = c.value("attack_arc", d.attackArc);
            d.windup = c.value("windup", d.windup);
            d.attackInterval = c.value("attack_interval", d.attackInterval);
            d.moveSpeed = c.value("move_speed", (d.dummy || d.npc) ? 0.0 : d.moveSpeed);
            d.aggroRadius = c.value("aggro_radius", d.aggroRadius);
            d.leashRadius = c.value("leash_radius", d.leashRadius);
            d.resetAfter = c.value("reset_after", d.resetAfter);
            d.hitsBack = c.value("hits_back", false);
            d.xp = c.value("xp", 0u);
            d.respawnSeconds = c.value("respawn_seconds", d.respawnSeconds);
            d.loot = c.value("loot", std::string());
            d.script = c.value("script", std::string());
            d.size = vec3(c, "size", d.size);
            d.color = color(c, "color", d.color);
            d.ai = c.value("ai", d.ai);
            for (const auto& a : c.value("abilities", json::array()))
            {
                CreatureDef::Ability ca;
                if (a.is_string()) ca.id = a.get<std::string>();
                else
                {
                    ca.id = a.at("id").get<std::string>();
                    ca.weight = a.value("weight", 1.0);
                    ca.minRange = a.value("min_range", 0.0);
                    ca.belowHealth = a.value("below_health", 1.0);
                }
                d.abilities.push_back(std::move(ca));
            }
            d.preferredRange = c.value("preferred_range", d.preferredRange);
            d.fleeRange = c.value("flee_range", d.fleeRange);
            d.spellPower = c.value("spell_power", 0.0);
            d.healingPower = c.value("healing_power", 0.0);
            d.patrolRadius = c.value("patrol_radius", 0.0);
            d.elite = c.value("elite", false);
            d.boss = c.value("boss", false);
            if (auto rr = c.find("rare"); rr != c.end() && rr->is_object()) // Stage 15
            {
                RareDef r;
                for (const auto& b : rr->value("biomes", json::array())) r.biomes.push_back(b.get<std::string>());
                r.minDistance = rr->value("min_distance", 0.0f);
                r.maxDistance = rr->value("max_distance", 0.0f);
                r.cave = rr->value("cave", false);
                r.minDepth = rr->value("min_depth", 0.0f);
                r.respawnMin = rr->value("respawn_min", r.respawnMin);
                r.respawnMax = rr->value("respawn_max", std::max(r.respawnMin, r.respawnMax));
                if (auto u = rr->find("unique"); u != rr->end() && u->is_object())
                {
                    r.uniqueAffix = u->value("affix", std::string());
                    r.uniqueSlot = u->value("slot", std::string());
                    for (const auto& f : u->value("focus", json::array())) r.uniqueFocus.push_back(f.get<std::string>());
                    r.uniqueChance = u->value("chance", r.uniqueChance);
                }
                if (r.biomes.empty() || r.respawnMin <= 0.0 || r.respawnMax < r.respawnMin || r.uniqueChance < 0.0 || r.uniqueChance > 1.0 ||
                    (r.maxDistance > 0.0f && r.maxDistance <= r.minDistance))
                {
                    err("creature " + d.id + ": rare needs biomes, 0 < respawn_min <= respawn_max, max_distance above min_distance (or 0), unique.chance 0..1");
                    continue;
                }
                d.rare = std::move(r);
            }
            if (auto wb = c.find("world_boss"); wb != c.end() && wb->is_object()) // Stage 15
            {
                WorldBossDef w;
                w.biome = wb->value("biome", std::string());
                w.minDistance = wb->value("min_distance", 0.0f);
                w.maxDistance = wb->value("max_distance", 0.0f);
                w.places = wb->value("places", w.places);
                w.arena = wb->value("arena", w.arena);
                w.respawnMin = wb->value("respawn_min", w.respawnMin);
                w.respawnMax = wb->value("respawn_max", std::max(w.respawnMin, w.respawnMax));
                w.warning = wb->value("warning", w.warning);
                if (w.biome.empty() || w.places < 1 || w.arena < 10.0f || w.respawnMin <= 0.0 || w.respawnMax < w.respawnMin || w.warning < 0.0 ||
                    (w.maxDistance > 0.0f && w.maxDistance <= w.minDistance))
                {
                    err("creature " + d.id + ": world_boss needs a biome, places >= 1, arena >= 10, 0 < respawn_min <= respawn_max, warning >= 0, max_distance above min_distance (or 0)");
                    continue;
                }
                d.worldBoss = std::move(w);
            }
            d.model = c.value("model", std::string());
            d.scale = c.value("scale", 1.0);
            for (const auto& f : c.value("clips", json::array())) d.clips.push_back(f.get<std::string>());
            if (auto ap = c.find("appearance"); ap != c.end() && ap->is_object())
                d.appearance = model::parseCreatureAppearanceRule(ap->dump());
            if (d.scale <= 0.0)
            {
                err("creature " + d.id + ": scale must be > 0");
                continue;
            }
            if (d.ai != "melee" && d.ai != "ranged" && d.ai != "caster" && d.ai != "support")
            {
                err("creature " + d.id + ": ai must be melee, ranged, caster or support");
                continue;
            }
            if (d.health <= 0 || d.level < 1 || d.windup < 0.1 || d.attackInterval < d.windup)
            {
                err("creature " + d.id + ": health > 0, level >= 1, windup >= 0.1 s and attack_interval >= windup required");
                continue;
            }
            m_creatures.push_back(std::move(d));
        }
        for (const auto& t : j.value("spawn_tables", json::array()))
        {
            SpawnTableDef d;
            d.id = t.at("id").get<std::string>();
            for (const auto& e : t.value("entries", json::array())) d.entries.push_back({e.at("creature").get<std::string>(), e.value("weight", 1.0)});
            if (t.contains("count"))
            {
                const auto& c = t.at("count");
                if (c.is_array() && c.size() == 2)
                {
                    d.countMin = c[0].get<int>();
                    d.countMax = c[1].get<int>();
                }
                else
                {
                    d.countMin = d.countMax = c.get<int>();
                }
            }
            d.spread = t.value("spread", d.spread);
            d.respawnSeconds = t.value("respawn_seconds", -1.0);
            if (d.entries.empty() || d.countMin < 1 || d.countMax < d.countMin || d.countMax > 12)
            {
                err("spawn table " + d.id + ": needs entries and a count of 1..12");
                continue;
            }
            m_spawnTables.push_back(std::move(d));
        }
    }
    catch (const json::exception& e)
    {
        err(e.what());
    }
}

void CombatDatabase::validate(const ItemDatabase* items, std::vector<std::string>& errors)
{
    index();
    auto unique = [&](const auto& v, const char* what)
    {
        std::set<std::string> seen;
        std::set<u32> hashes;
        for (const auto& x : v)
        {
            if (!seen.insert(x.id).second) errors.push_back(std::string("duplicate ") + what + " '" + x.id + "'");
            if (!hashes.insert(ItemDatabase::hashId(x.id)).second) errors.push_back(std::string(what) + " '" + x.id + "': id hash collides with another");
        }
    };
    unique(m_classes, "class");
    unique(m_kits, "kit");
    for (const auto& k : m_kits)
        if (cls(k.id)) errors.push_back("kit " + k.id + ": a class has the same id");
    unique(m_abilities, "ability");
    unique(m_statuses, "status");
    unique(m_creatures, "creature");

    const auto& p = m_progression;
    if (p.levelCap < 2 || p.levelCap > 100) errors.push_back("progression: level_cap must be 2..100");
    if (p.specLevel < 2 || p.specLevel > p.levelCap) errors.push_back("progression: spec_level must be 2..level_cap");
    const bool tier3 = std::any_of(m_classes.begin(), m_classes.end(), [](const ClassDef& c)
    { return c.tier == 3; });
    if (tier3 && (p.spec2Level <= p.specLevel || p.spec2Level > p.levelCap)) errors.push_back("progression: spec2_level must be above spec_level, up to level_cap");
    if (!m_classes.empty() && p.xpToNext.size() != static_cast<size_t>(std::max(0, p.levelCap - 1)))
        errors.push_back("progression: xp_to_next needs level_cap - 1 entries");
    for (u32 x : p.xpToNext)
        if (x == 0) errors.push_back("progression: xp_to_next entries must be > 0");

    for (const auto& c : m_classes)
    {
        if (c.tier == 1)
        {
            if (!c.parent.empty()) errors.push_back("class " + c.id + ": a tier 1 class has no parent");
        }
        else
        {
            const ClassDef* parent = cls(c.parent);
            if (!parent) errors.push_back("class " + c.id + ": unknown parent '" + c.parent + "'");
            else if (parent->tier != c.tier - 1) errors.push_back("class " + c.id + ": parent must be one tier lower");
            if (c.tier > 3) errors.push_back("class " + c.id + ": tier must be 1, 2 or 3");
            if (c.tier == 2 && c.unlockLevel < p.specLevel) errors.push_back("class " + c.id + ": unlock_level must be >= spec_level");
            if (c.tier == 3 && c.unlockLevel < p.spec2Level) errors.push_back("class " + c.id + ": unlock_level must be >= spec2_level");
        }
        if (!c.kit.empty() && !kit(c.kit)) errors.push_back("class " + c.id + ": unknown kit '" + c.kit + "'");
        if (!c.kit.empty() && c.tier == 1) errors.push_back("class " + c.id + ": a tier 1 class has no kit");
        for (const auto& g : c.abilities)
        {
            if (!ability(g.ability)) errors.push_back("class " + c.id + ": unknown ability '" + g.ability + "'");
            if (g.level < 1 || g.level > p.levelCap) errors.push_back("class " + c.id + ": ability level out of range");
        }
    }
    if (!m_talentTrees.empty() && (p.talentFrom < 1 || p.talentFrom > p.levelCap)) errors.push_back("progression: talent_from must be 1..level_cap");
    if (p.talentEvery < 1 || p.talentEvery > 10) errors.push_back("progression: talent_every must be 1..10");
    if (p.talentRowPoints < 0 || p.talentRowPoints > 10) errors.push_back("progression: talent_row_points must be 0..10");
    {
        std::set<std::string> trees, talents;
        for (const auto& t : m_talentTrees)
        {
            const std::string where = "talent tree " + t.cls;
            const ClassDef* c = cls(t.cls);
            if (!c) errors.push_back(where + ": unknown class");
            else if (c->tier != 2) errors.push_back(where + ": talent trees belong to tier 2 classes");
            if (!trees.insert(t.cls).second) errors.push_back(where + ": one tree per class");
            if (t.branches.empty() || t.branches.size() > 6) errors.push_back(where + ": 1 to 6 branches");
            std::set<std::string> branches;
            for (const auto& b : t.branches)
            {
                if (!branches.insert(b.id).second) errors.push_back(where + ": duplicate branch '" + b.id + "'");
                if (b.talents.empty() || b.talents.size() > 12) errors.push_back(where + ": branch " + b.id + " needs 1 to 12 talents");
                for (const auto& d : b.talents)
                {
                    const std::string tw = "talent " + d.id;
                    if (!talents.insert(d.id).second || cls(d.id) || ability(d.id)) errors.push_back(tw + ": duplicate id");
                    if (d.row < 1 || d.row > 5) errors.push_back(tw + ": row must be 1..5");
                    if (d.ranks < 1 || d.ranks > 3) errors.push_back(tw + ": ranks must be 1..3");
                    for (double v : {d.cost, d.cooldown, d.power})
                        if (v < -0.9 || v > 2.0) errors.push_back(tw + ": cost, cooldown and power must be -0.9..2 a rank");
                    if (!d.ability.empty() && !ability(d.ability)) errors.push_back(tw + ": unknown ability '" + d.ability + "'");
                    if (d.ability.empty() && (d.cost != 0.0 || d.cooldown != 0.0 || d.power != 0.0)) errors.push_back(tw + ": cost, cooldown and power need an ability");
                    if (!d.grants.empty() && !ability(d.grants)) errors.push_back(tw + ": unknown ability '" + d.grants + "' to grant");
                    if (!d.script.empty() && (!d.script.starts_with("assets:/scripts/") || !d.script.ends_with(".lua")))
                        errors.push_back(tw + ": script must be an assets:/scripts/... .lua module");
                }
                // Every row must be reachable: the ranks in the rows below it add up to what it needs.
                for (const auto& d : b.talents)
                {
                    int below = 0;
                    for (const auto& o : b.talents)
                        if (o.row < d.row) below += o.ranks;
                    if (const int need = (d.row - 1) * p.talentRowPoints; below < need)
                        errors.push_back(std::format("talent {}: row {} needs {} points in branch {}, but its rows below hold {}", d.id, d.row, need, b.id, below));
                }
            }
        }
    }
    for (const auto& k : m_kits)
        for (const auto& g : k.abilities)
        {
            if (!ability(g.ability)) errors.push_back("kit " + k.id + ": unknown ability '" + g.ability + "'");
            if (g.level < 1 || g.level > p.levelCap) errors.push_back("kit " + k.id + ": ability level out of range");
        }
    for (const auto& a : m_abilities)
    {
        for (const auto* list : {&a.statuses, &a.selfStatuses})
            for (const auto& s : *list)
                if (!status(s)) errors.push_back("ability " + a.id + ": unknown status '" + s + "'");
        if (!a.weapon.empty() && a.weapon != "melee" && a.weapon != "bow" && a.weapon != "staff" && a.weapon != "shield" && a.weapon != "dagger")
            errors.push_back("ability " + a.id + ": weapon must be melee, dagger, bow, staff or shield");
    }
    for (const auto& c : m_creatures)
    {
        if (!c.loot.empty() && items && !items->lootTable(c.loot)) errors.push_back("creature " + c.id + ": unknown loot table '" + c.loot + "'");
        for (const auto& a : c.abilities)
            if (!ability(a.id)) errors.push_back("creature " + c.id + ": unknown ability '" + a.id + "'");
    }
    unique(m_spawnTables, "spawn table");
    for (const auto& t : m_spawnTables)
        for (const auto& e : t.entries)
            if (!creature(e.creature)) errors.push_back("spawn table " + t.id + ": unknown creature '" + e.creature + "'");
}

bool CombatDatabase::load(const vfs::Vfs& vfs, const ItemDatabase* items, std::string* error)
{
    std::vector<std::string> errors;
    for (const char* dir : {"assets:/data/classes", "assets:/data/abilities", "assets:/data/statuses", "assets:/data/creatures", "assets:/data/spawns"})
    {
        auto files = vfs.list(dir);
        std::sort(files.begin(), files.end());
        for (const auto& path : files)
            if (path.ends_with(".json")) parse(vfs.readText(path).value_or(""), path, errors);
    }
    validate(items, errors);
    if (!errors.empty())
    {
        if (error) *error = errors.front();
        return false;
    }
    return true;
}

void CombatDatabase::index()
{
    m_abilityHash.clear();
    m_statusHash.clear();
    m_creatureHash.clear();
    m_classHash.clear();
    for (size_t i = 0; i < m_abilities.size(); ++i) m_abilityHash[ItemDatabase::hashId(m_abilities[i].id)] = i;
    for (size_t i = 0; i < m_statuses.size(); ++i) m_statusHash[ItemDatabase::hashId(m_statuses[i].id)] = i;
    for (size_t i = 0; i < m_creatures.size(); ++i) m_creatureHash[ItemDatabase::hashId(m_creatures[i].id)] = i;
    for (size_t i = 0; i < m_classes.size(); ++i) m_classHash[ItemDatabase::hashId(m_classes[i].id)] = i;
}

const ClassDef* CombatDatabase::cls(std::string_view id) const { return findById(m_classes, id); }
const ClassDef* CombatDatabase::kit(std::string_view id) const { return findById(m_kits, id); }

int ProgressionDef::talentPoints(int level) const
{
    if (level < talentFrom) return 0;
    return (level - talentFrom) / std::max(1, talentEvery) + 1;
}

const TalentTree* CombatDatabase::talentTree(std::string_view c) const
{
    for (const auto& t : m_talentTrees)
        if (t.cls == c) return &t;
    return nullptr;
}

CombatDatabase::TalentRef CombatDatabase::talent(std::string_view id) const
{
    for (const auto& t : m_talentTrees)
        for (const auto& b : t.branches)
            for (const auto& d : b.talents)
                if (d.id == id) return {&t, &b, &d};
    return {};
}

int CombatDatabase::talentSpent(const TalentRanks& learned)
{
    int n = 0;
    for (const auto& [_, r] : learned) n += r;
    return n;
}

int CombatDatabase::branchSpent(const TalentBranch& b, const TalentRanks& learned)
{
    int n = 0;
    for (const auto& d : b.talents)
        if (auto it = learned.find(d.id); it != learned.end()) n += it->second;
    return n;
}

std::string CombatDatabase::talentBlocker(std::string_view tier2, const TalentRanks& learned, int level, std::string_view id) const
{
    const TalentRef r = talent(id);
    if (!r.talent) return "Unknown talent";
    if (tier2.empty() || r.tree->cls != tier2) return "That isn't one of your talents";
    const auto it = learned.find(r.talent->id);
    const int rank = it == learned.end() ? 0 : it->second;
    if (rank >= r.talent->ranks) return r.talent->name + " is at its top rank";
    if (talentSpent(learned) >= m_progression.talentPoints(level))
        return level < m_progression.talentFrom ? std::format("Talents start at level {}", m_progression.talentFrom) : std::string("No talent points left");
    const int need = (r.talent->row - 1) * m_progression.talentRowPoints;
    if (branchSpent(*r.branch, learned) < need) return std::format("Spend {} points in {} first", need, r.branch->name);
    if (!r.branch->exclusive.empty())
        for (const auto& b : r.tree->branches)
            if (&b != r.branch && b.exclusive == r.branch->exclusive && branchSpent(b, learned) > 0)
                return std::format("You chose {}: only one of these", b.name);
    return {};
}

TalentRanks CombatDatabase::validTalents(std::string_view tier2, const TalentRanks& learned, int level) const
{
    // Re-learn rank by rank, lowest rows first: anything the rules refuse means the set is stale.
    std::vector<std::pair<int, std::string>> order;
    for (const auto& [id, r] : learned)
    {
        const TalentRef t = talent(id);
        if (!t.talent || r < 1) return {};
        order.push_back({t.talent->row, id});
    }
    std::sort(order.begin(), order.end());
    TalentRanks out;
    for (const auto& [_, id] : order)
        for (int i = 0; i < learned.at(id); ++i)
        {
            if (!talentBlocker(tier2, out, level, id).empty()) return {};
            ++out[id];
        }
    return out;
}

StatMap CombatDatabase::talentStats(const TalentRanks& learned) const
{
    StatMap out;
    for (const auto& [id, r] : learned)
        if (const TalentRef t = talent(id); t.talent)
            for (const auto& [k, v] : t.talent->stats) out[k] += v * r;
    return out;
}

std::vector<const AbilityDef*> CombatDatabase::talentGrants(const TalentRanks& learned) const
{
    std::vector<const AbilityDef*> out;
    for (const auto& [id, r] : learned)
        if (const TalentRef t = talent(id); t.talent && r > 0 && !t.talent->grants.empty())
            if (const AbilityDef* a = ability(t.talent->grants)) out.push_back(a);
    return out;
}

AbilityTalentMod CombatDatabase::talentMod(const TalentRanks& learned, std::string_view a) const
{
    AbilityTalentMod m;
    for (const auto& [id, r] : learned)
        if (const TalentRef t = talent(id); t.talent && t.talent->ability == a)
        {
            m.cost += t.talent->cost * r;
            m.cooldown += t.talent->cooldown * r;
            m.power += t.talent->power * r;
        }
    m.cost = std::max(0.0, m.cost);
    m.cooldown = std::max(0.1, m.cooldown);
    m.power = std::max(0.0, m.power);
    return m;
}
const AbilityDef* CombatDatabase::ability(std::string_view id) const { return findById(m_abilities, id); }
const StatusDef* CombatDatabase::status(std::string_view id) const { return findById(m_statuses, id); }
const CreatureDef* CombatDatabase::creature(std::string_view id) const { return findById(m_creatures, id); }
const SpawnTableDef* CombatDatabase::spawnTable(std::string_view id) const { return findById(m_spawnTables, id); }
const AbilityDef* CombatDatabase::abilityByHash(u32 h) const { return byHash(m_abilities, m_abilityHash, h); }
const StatusDef* CombatDatabase::statusByHash(u32 h) const { return byHash(m_statuses, m_statusHash, h); }
const CreatureDef* CombatDatabase::creatureByHash(u32 h) const { return byHash(m_creatures, m_creatureHash, h); }
const ClassDef* CombatDatabase::classByHash(u32 h) const { return byHash(m_classes, m_classHash, h); }

std::vector<const ClassDef*> CombatDatabase::starters() const
{
    std::vector<const ClassDef*> out;
    for (const auto& c : m_classes)
        if (c.tier == 1) out.push_back(&c);
    return out;
}

std::vector<const ClassDef*> CombatDatabase::specializations(std::string_view parent) const
{
    std::vector<const ClassDef*> out;
    for (const auto& c : m_classes)
        if (c.parent == parent) out.push_back(&c);
    return out;
}

std::vector<const ClassDef*> CombatDatabase::lineage(std::string_view starter, std::string_view spec) const
{
    std::vector<const ClassDef*> out;
    for (const ClassDef* c = spec.empty() ? nullptr : cls(spec); c && c->tier > 1 && out.size() < 3; c = cls(c->parent))
        out.insert(out.begin(), c);
    if (out.empty() || out.front()->tier != 2 || out.front()->parent != starter) return {};
    return out;
}

int CombatDatabase::nextChoiceTier(std::string_view starter, std::string_view spec, int level) const
{
    if (starter.empty() || !cls(starter)) return 0;
    const auto line = lineage(starter, spec);
    const std::string_view from = line.empty() ? starter : std::string_view(line.back()->id);
    const int tier = line.empty() ? 2 : line.back()->tier + 1;
    if (tier > 3 || level < (tier == 2 ? m_progression.specLevel : m_progression.spec2Level)) return 0;
    return specializations(from).empty() ? 0 : tier;
}

StatMap CombatDatabase::classStats(std::string_view starter, std::string_view spec, int level) const
{
    StatMap out;
    auto add = [&](const ClassDef* c)
    {
        if (!c) return;
        for (const auto& [k, v] : c->baseStats) out[k] += v;
        for (const auto& [k, v] : c->perLevel) out[k] += v * static_cast<double>(std::max(0, level - 1));
    };
    add(cls(starter));
    for (const ClassDef* c : lineage(starter, spec))
    {
        add(c);
        if (!c->kit.empty()) add(kit(c->kit));
    }
    return out;
}

std::vector<const AbilityDef*> CombatDatabase::knownAbilities(std::string_view starter, std::string_view spec, int level) const
{
    std::vector<const AbilityDef*> out;
    auto add = [&](const ClassDef* c)
    {
        if (!c) return;
        for (const auto& g : c->abilities)
            if (g.level <= level)
                if (const AbilityDef* a = ability(g.ability); a && std::find(out.begin(), out.end(), a) == out.end()) out.push_back(a);
    };
    add(cls(starter));
    for (const ClassDef* c : lineage(starter, spec))
    {
        add(c);
        if (!c->kit.empty()) add(kit(c->kit));
    }
    return out;
}

} // namespace bq
