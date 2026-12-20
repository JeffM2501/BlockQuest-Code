#include "bq/combat/Combat.h"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>
#include <cmath>

namespace bq
{

namespace
{
constexpr double kPi = 3.14159265358979323846;

double stat(const StatMap& s, const char* k, double def = 0.0)
{
    auto it = s.find(k);
    return it == s.end() ? def : it->second;
}

float wrapAngle(float a)
{
    while (a > static_cast<float>(kPi)) a -= static_cast<float>(2.0 * kPi);
    while (a < -static_cast<float>(kPi)) a += static_cast<float>(2.0 * kPi);
    return a;
}
} // namespace

// ---- damage and healing ---------------------------------------------------------------------

double mitigation(double resist, int attackerLevel)
{
    if (resist <= 0.0) return 0.0;
    return resist / (resist + 50.0 + 10.0 * static_cast<double>(std::max(1, attackerLevel)));
}

HitResult computeHit(const HitInput& in)
{
    HitResult r;
    const bool crit = in.roll < std::clamp(in.critChance, 0.0, 1.0);
    double amount = std::max(0.0, in.power + in.coeff * std::max(0.0, in.attackerStat));
    if (crit) amount *= kCritMultiplier;
    if (in.heal)
    {
        r.amount = amount;
        r.kind = crit ? HitKind::HealCrit : HitKind::Heal;
        return r;
    }
    if (in.invulnerable)
    {
        r.kind = HitKind::Dodged;
        return r;
    }
    amount *= std::max(0.0, in.damageDoneMult);
    amount *= 1.0 - mitigation(in.resist, in.attackerLevel);
    if (in.blocked && in.type == DamageType::Physical)
    {
        amount *= 1.0 - std::clamp(in.blockPower, 0.0, 0.9);
        r.kind = HitKind::Blocked;
    }
    else
    {
        r.kind = crit ? HitKind::Crit : HitKind::Hit;
    }
    amount *= std::max(0.0, in.damageTakenMult);
    r.amount = amount;
    return r;
}

bool insideBlockArc(const glm::vec3& defenderPos, float defenderYaw, const glm::vec3& attackerPos)
{
    return insideArc(defenderPos, defenderYaw, attackerPos, 1e6f, static_cast<float>(kBlockArcDegrees));
}

bool insideArc(const glm::vec3& origin, float yaw, const glm::vec3& target, float range, float arcDegrees)
{
    const glm::vec3 d = target - origin;
    const float flat = std::sqrt(d.x * d.x + d.z * d.z);
    if (glm::length(d) > range) return false;
    if (flat < 0.3f) return true; // standing on top of each other
    const float angle = std::atan2(d.x, -d.z);
    return std::abs(wrapAngle(angle - yaw)) <= glm::radians(arcDegrees) * 0.5f;
}

// ---- vitals -----------------------------------------------------------------------------------

double Vitals::resource(ResourceKind k) const
{
    switch (k)
    {
        case ResourceKind::Stamina: return stamina;
        case ResourceKind::Mana: return mana;
        case ResourceKind::None: break;
    }
    return 1e9;
}

bool Vitals::spend(ResourceKind k, double amount)
{
    if (amount <= 0.0 || k == ResourceKind::None) return true;
    double& pool = k == ResourceKind::Stamina ? stamina : mana;
    if (pool + 1e-9 < amount) return false;
    pool = std::max(0.0, pool - amount);
    return true;
}

void applyMaxima(Vitals& v, const StatMap& s)
{
    const double mh = std::max(1.0, stat(s, "max_health", 100.0));
    if (std::abs(mh - v.maxHealth) > 1e-9)
    {
        const double frac = v.maxHealth > 0.0 ? v.health / v.maxHealth : 1.0;
        v.maxHealth = mh;
        if (v.health > 0.0) v.health = std::clamp(frac * mh, 1.0, mh);
    }
    v.maxStamina = std::max(0.0, stat(s, "max_stamina", 100.0));
    v.maxMana = std::max(0.0, stat(s, "max_mana", 100.0));
    v.stamina = std::min(v.stamina, v.maxStamina);
    v.mana = std::min(v.mana, v.maxMana);
}

void regenerate(Vitals& v, const StatMap& s, double dt, bool inCombat)
{
    if (!v.alive()) return;
    v.stamina = std::min(v.maxStamina, v.stamina + stat(s, "stamina_regen", 12.0) * dt);
    v.mana = std::min(v.maxMana, v.mana + stat(s, "mana_regen", 3.0) * dt * (inCombat ? 1.0 : 3.0));
    if (!inCombat) v.health = std::min(v.maxHealth, v.health + v.maxHealth * 0.05 * dt);
}

// ---- movement stamina -------------------------------------------------------------------------

bool payMoveStamina(Vitals& v, bool exhausted, MoveEffort effort, const StatMap& s, const MoveStaminaRates& rates, double dt)
{
    if (!v.alive()) return false;
    double cost = 0.0;
    switch (effort)
    {
        case MoveEffort::Sprint: cost = rates.sprint * stat(s, "sprint_cost", 1.0); break;
        case MoveEffort::Hang: cost = rates.hang * stat(s, "climb_cost", 1.0); break;
        case MoveEffort::Climb: cost = rates.climb * stat(s, "climb_cost", 1.0); break;
        case MoveEffort::None: break;
    }
    if (cost > 0.0)
    {
        v.stamina = std::max(0.0, v.stamina - (cost + stat(s, "stamina_regen", 12.0)) * dt);
        if (v.stamina <= 0.0) return true;
    }
    return exhausted && v.stamina < rates.recoverFraction * v.maxStamina;
}

// ---- status effects ---------------------------------------------------------------------------

bool ticksDamage(const StatusDef& def)
{
    return def.harmful && !def.tickHeals && def.tickInterval > 0.0 && (def.tickPower > 0.0 || def.tickCoeff > 0.0);
}

double dotDurationScale(const StatMap& bearerStats)
{
    const auto it = bearerStats.find("dot_resist");
    return 1.0 - std::clamp(it == bearerStats.end() ? 0.0 : it->second, 0.0, kMaxDotResist);
}

bool StatusSet::apply(const StatusDef& def, EntityRef caster, double casterPower, int casterLevel, double durationScale)
{
    const double duration = def.duration * durationScale;
    auto make = [&]
    {
        ActiveStatus a;
        a.def = &def;
        a.caster = caster;
        a.remaining = duration;
        a.nextTick = def.tickInterval;
        a.casterPower = casterPower;
        a.casterLevel = casterLevel;
        a.absorbLeft = def.absorb + def.absorbCoeff * casterPower;
        return a;
    };
    for (auto& a : m_active)
    {
        if (a.def != &def) continue;
        if (def.stacking == StatusDef::Stacking::PerCaster && a.caster != caster) continue;
        a.remaining = duration;
        a.caster = caster;
        a.casterPower = std::max(a.casterPower, casterPower);
        a.casterLevel = casterLevel;
        if (def.stacking == StatusDef::Stacking::Stack) a.stacks = std::min(def.maxStacks, a.stacks + 1);
        a.absorbLeft = std::max(a.absorbLeft, def.absorb + def.absorbCoeff * casterPower);
        ++m_version;
        return true;
    }
    m_active.push_back(make());
    ++m_version;
    return true;
}

bool StatusSet::remove(std::string_view id, EntityRef caster, std::vector<ActiveStatus>* gone)
{
    const size_t before = m_active.size();
    std::erase_if(m_active, [&](const ActiveStatus& a)
    {
        const bool go = a.def->id == id && (caster == 0 || a.caster == caster);
        if (go && gone) gone->push_back(a);
        return go;
    });
    if (m_active.size() == before) return false;
    ++m_version;
    return true;
}

size_t StatusSet::purge(bool harmful, std::vector<ActiveStatus>* gone)
{
    const size_t before = m_active.size();
    std::erase_if(m_active, [&](const ActiveStatus& a)
    {
        const bool go = a.def->harmful == harmful;
        if (go && gone) gone->push_back(a);
        return go;
    });
    if (m_active.size() != before) ++m_version;
    return before - m_active.size();
}

void StatusSet::update(double dt, std::vector<StatusTick>& ticks, std::vector<ActiveStatus>& expired)
{
    bool changed = false;
    for (auto& a : m_active)
    {
        const StatusDef& d = *a.def;
        if (d.tickInterval > 0.0)
        {
            a.nextTick -= dt;
            // At most one tick per step, plus a final one if the status ends within the step.
            while (a.nextTick <= 1e-9 && a.remaining > 1e-9)
            {
                StatusTick t;
                t.def = &d;
                t.caster = a.caster;
                t.amount = (d.tickPower + d.tickCoeff * a.casterPower) * a.stacks;
                t.heals = d.tickHeals;
                t.type = d.tickType;
                t.casterLevel = a.casterLevel;
                t.stacks = a.stacks;
                ticks.push_back(t);
                a.nextTick += d.tickInterval;
            }
        }
        a.remaining -= dt;
    }
    for (auto it = m_active.begin(); it != m_active.end();)
    {
        const bool shieldGone = it->def->absorb + it->def->absorbCoeff > 0.0 && it->absorbLeft <= 1e-6;
        if (it->remaining <= 1e-9 || shieldGone)
        {
            expired.push_back(*it);
            it = m_active.erase(it);
            changed = true;
        }
        else
        {
            ++it;
        }
    }
    if (changed) ++m_version;
}

bool StatusSet::has(std::string_view id) const
{
    return std::any_of(m_active.begin(), m_active.end(), [&](const ActiveStatus& a)
    {
        return a.def->id == id;
    });
}
bool StatusSet::stunned() const
{
    return std::any_of(m_active.begin(), m_active.end(), [](const ActiveStatus& a)
    {
        return a.def->stun;
    });
}
bool StatusSet::rooted() const
{
    return std::any_of(m_active.begin(), m_active.end(), [](const ActiveStatus& a)
    {
        return a.def->root || a.def->stun;
    });
}
bool StatusSet::silenced() const
{
    return std::any_of(m_active.begin(), m_active.end(), [](const ActiveStatus& a)
    {
        return a.def->silence || a.def->stun;
    });
}
bool StatusSet::hidden() const
{
    return std::any_of(m_active.begin(), m_active.end(), [](const ActiveStatus& a)
    {
        return a.def->hidden;
    });
}

bool StatusSet::invulnerable() const
{
    return std::any_of(m_active.begin(), m_active.end(), [](const ActiveStatus& a)
    {
        return a.def->invulnerable;
    });
}

EntityRef StatusSet::taunter() const
{
    EntityRef out = 0;
    double best = -1.0;
    for (const auto& a : m_active)
        if (a.def->taunt && a.remaining > best)
        {
            best = a.remaining;
            out = a.caster;
        }
    return out;
}

double StatusSet::reflect() const
{
    double r = 0.0;
    for (const auto& a : m_active) r += a.def->reflect * a.stacks;
    return r;
}

void StatusSet::modify(StatMap& s) const
{
    StatMap percent;
    for (const auto& a : m_active)
    {
        for (const auto& [k, v] : a.def->flat) s[k] += v * a.stacks;
        for (const auto& [k, v] : a.def->percent) percent[k] += v * a.stacks;
    }
    for (const auto& [k, v] : percent) s[k] = s[k] * std::max(0.0, 1.0 + v);
}

double StatusSet::absorb(double amount)
{
    for (auto& a : m_active)
    {
        if (amount <= 0.0) break;
        if (a.absorbLeft <= 0.0) continue;
        const double soak = std::min(a.absorbLeft, amount);
        a.absorbLeft -= soak;
        amount -= soak;
        ++m_version;
    }
    return amount;
}

// ---- lag compensation -------------------------------------------------------------------------

void PositionHistory::record(u32 tick, const glm::vec3& position, float yaw)
{
    m_samples[m_head] = {tick, position, yaw};
    m_head = (m_head + 1) % kSize;
    m_count = std::min(m_count + 1, kSize);
}

std::optional<glm::vec3> PositionHistory::at(u32 tick) const
{
    if (m_count == 0) return std::nullopt;
    const Sample* best = nullptr;
    u32 bestDist = ~0u;
    for (size_t i = 0; i < m_count; ++i)
    {
        const Sample& s = m_samples[(m_head + kSize - 1 - i) % kSize];
        const u32 d = s.tick > tick ? s.tick - tick : tick - s.tick;
        if (d < bestDist)
        {
            bestDist = d;
            best = &s;
        }
        if (d == 0) break;
    }
    return best->position;
}

u32 rewindTick(u32 serverTick, u32 clientViewTick, u32 maxRewindTicks)
{
    if (clientViewTick > serverTick) return serverTick;
    return std::max(clientViewTick, serverTick > maxRewindTicks ? serverTick - maxRewindTicks : 0u);
}

// ---- geometry ---------------------------------------------------------------------------------

std::optional<float> rayBox(const glm::vec3& o, const glm::vec3& d, float maxDist, const glm::vec3& feet, const glm::vec3& size)
{
    const glm::vec3 lo{feet.x - size.x * 0.5f, feet.y, feet.z - size.z * 0.5f};
    const glm::vec3 hi{feet.x + size.x * 0.5f, feet.y + size.y, feet.z + size.z * 0.5f};
    float t0 = 0.0f, t1 = maxDist;
    for (int a = 0; a < 3; ++a)
    {
        if (std::abs(d[a]) < 1e-8f)
        {
            if (o[a] < lo[a] || o[a] > hi[a]) return std::nullopt;
            continue;
        }
        float n = (lo[a] - o[a]) / d[a], f = (hi[a] - o[a]) / d[a];
        if (n > f) std::swap(n, f);
        t0 = std::max(t0, n);
        t1 = std::min(t1, f);
        if (t0 > t1) return std::nullopt;
    }
    return t0;
}

float segmentBoxDistance(const glm::vec3& a, const glm::vec3& b, const glm::vec3& feet, const glm::vec3& size)
{
    const glm::vec3 lo{feet.x - size.x * 0.5f, feet.y, feet.z - size.z * 0.5f};
    const glm::vec3 hi{feet.x + size.x * 0.5f, feet.y + size.y, feet.z + size.z * 0.5f};
    // Sample the segment (projectile steps are short, so 8 samples is plenty).
    float best = 1e9f;
    for (int i = 0; i <= 8; ++i)
    {
        const glm::vec3 p = a + (b - a) * (static_cast<float>(i) / 8.0f);
        const glm::vec3 c = glm::clamp(p, lo, hi);
        best = std::min(best, glm::length(p - c));
    }
    return best;
}

} // namespace bq
