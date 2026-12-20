// Combat rules (Stage 4, docs/COMBAT.md): formulas, vitals, statuses, lag-compensation history,
// geometry, and combat data parsing / validation.
#include <doctest.h>

#include "bq/combat/Combat.h"
#include "bq/combat/CombatData.h"

#include <cmath>

using namespace bq;

namespace
{

CombatDatabase parseDb(const char* json, std::vector<std::string>& errors)
{
    CombatDatabase db;
    db.parse(json, "test.json", errors);
    db.validate(nullptr, errors);
    return db;
}

} // namespace

TEST_CASE("Combat: damage, mitigation, crits, blocks and heals")
{
    CHECK(mitigation(0, 1) == 0.0);
    CHECK(mitigation(60, 1) == doctest::Approx(0.5));         // 60 / (60 + 50 + 10)
    CHECK(mitigation(60, 6) == doctest::Approx(60.0 / 170.0)); // higher-level attackers punch through more

    HitInput in;
    in.power = 10;
    in.coeff = 0.5;
    in.attackerStat = 20; // damage 20 -> 10 + 10 = 20 raw
    in.critChance = 0.25;
    in.roll = 0.5;
    auto r = computeHit(in);
    CHECK(r.kind == HitKind::Hit);
    CHECK(r.amount == doctest::Approx(20.0));

    in.roll = 0.1; // below the crit chance
    r = computeHit(in);
    CHECK(r.kind == HitKind::Crit);
    CHECK(r.amount == doctest::Approx(30.0));

    in.roll = 0.9;
    in.resist = 60;
    CHECK(computeHit(in).amount == doctest::Approx(10.0));

    in.blocked = true;
    in.blockPower = 0.6;
    r = computeHit(in);
    CHECK(r.kind == HitKind::Blocked);
    CHECK(r.amount == doctest::Approx(4.0));

    in.type = DamageType::Magic; // blocks only stop physical damage
    r = computeHit(in);
    CHECK(r.kind == HitKind::Hit);
    CHECK(r.amount == doctest::Approx(10.0));

    in.invulnerable = true;
    r = computeHit(in);
    CHECK(r.kind == HitKind::Dodged);
    CHECK(r.amount == 0.0);

    HitInput heal;
    heal.heal = true;
    heal.power = 30;
    heal.coeff = 1.0;
    heal.attackerStat = 10;
    heal.resist = 500;       // ignored for heals
    heal.invulnerable = true; // so is invulnerability
    r = computeHit(heal);
    CHECK(r.kind == HitKind::Heal);
    CHECK(r.amount == doctest::Approx(40.0));

    HitInput mult;
    mult.power = 10;
    mult.damageDoneMult = 1.5;
    mult.damageTakenMult = 0.5;
    CHECK(computeHit(mult).amount == doctest::Approx(7.5));
}

TEST_CASE("Combat: arcs, block arc and geometry")
{
    const glm::vec3 o{0, 0, 0};
    // yaw 0 faces -z.
    CHECK(insideArc(o, 0.0f, {0, 0, -2}, 3.0f, 90.0f));
    CHECK_FALSE(insideArc(o, 0.0f, {0, 0, 2}, 3.0f, 90.0f));  // behind
    CHECK_FALSE(insideArc(o, 0.0f, {0, 0, -4}, 3.0f, 90.0f)); // too far
    CHECK(insideArc(o, 0.0f, {1.9f, 0, -2}, 3.0f, 100.0f));   // 43.5 degrees off
    CHECK_FALSE(insideArc(o, 0.0f, {2.5f, 0, -2}, 3.5f, 90.0f));
    CHECK(insideBlockArc(o, 0.0f, {0.5f, 0, -3}));
    CHECK_FALSE(insideBlockArc(o, 0.0f, {0, 0, 3}));
    CHECK(insideBlockArc(o, 3.14159f, {0, 0, 3})); // turned around

    const glm::vec3 feet{0, 0, -5}, size{0.6f, 1.8f, 0.6f};
    auto t = rayBox({0, 1, 0}, {0, 0, -1}, 10.0f, feet, size);
    REQUIRE(t);
    CHECK(*t == doctest::Approx(4.7f));
    CHECK_FALSE(rayBox({0, 1, 0}, {0, 0, 1}, 10.0f, feet, size));
    CHECK_FALSE(rayBox({0, 3, 0}, {0, 0, -1}, 10.0f, feet, size)); // over its head
    CHECK(segmentBoxDistance({0, 1, -3}, {0, 1, -7}, feet, size) == doctest::Approx(0.0f));
    CHECK(segmentBoxDistance({2, 1, -3}, {2, 1, -7}, feet, size) == doctest::Approx(1.7f));
}

TEST_CASE("Combat: vitals, resources and regen")
{
    Vitals v;
    StatMap s{{"max_health", 200}, {"max_stamina", 80}, {"max_mana", 50}, {"stamina_regen", 10}, {"mana_regen", 2}};
    applyMaxima(v, s);
    CHECK(v.maxHealth == 200);
    CHECK(v.health == doctest::Approx(200)); // same fraction (full)
    CHECK(v.stamina == 80);
    CHECK(v.mana == 50);
    CHECK(v.spend(ResourceKind::Stamina, 30));
    CHECK_FALSE(v.spend(ResourceKind::Stamina, 60)); // not enough: nothing spent
    CHECK(v.stamina == doctest::Approx(50));
    CHECK(v.spend(ResourceKind::None, 999));
    regenerate(v, s, 1.0, true);
    CHECK(v.stamina == doctest::Approx(60));
    v.health = 100;
    regenerate(v, s, 1.0, true);
    CHECK(v.health == doctest::Approx(100)); // no health regen in combat
    regenerate(v, s, 1.0, false);
    CHECK(v.health == doctest::Approx(110)); // 5% per second out of combat
    v.health = 0;
    regenerate(v, s, 1.0, false);
    CHECK(v.health == 0); // the dead don't regen

    Vitals w;
    w.health = 50;
    applyMaxima(w, {{"max_health", 200}});
    CHECK(w.health == doctest::Approx(100)); // half health stays half
}

TEST_CASE("Combat: statuses stack, tick, shield, control and expire")
{
    std::vector<std::string> errors;
    const auto db = parseDb(R"({
        "statuses": [
          { "id": "burn", "duration": 4, "tick_interval": 1, "tick_power": 5, "tick_coeff": 0.1, "stacking": "stack", "max_stacks": 3 },
          { "id": "renew", "harmful": false, "duration": 3, "tick_interval": 1, "tick_power": 8, "tick_heals": true },
          { "id": "bleed", "duration": 2, "tick_interval": 1, "tick_power": 2, "tick_type": "physical", "stacking": "per_caster" },
          { "id": "ward", "harmful": false, "duration": 10, "absorb": 20, "absorb_coeff": 1 },
          { "id": "stun", "duration": 1, "stun": true },
          { "id": "slow", "duration": 3, "percent": { "move_speed": -0.4 } },
          { "id": "rage", "harmful": false, "duration": 5, "flat": { "damage": 4 }, "percent": { "damage": 0.25 } },
          { "id": "taunt", "duration": 4, "taunt": true }
        ]
    })",
        errors);
    REQUIRE(errors.empty());

    StatusSet set;
    CHECK(set.apply(*db.status("burn"), 7, 50.0, 3));
    set.apply(*db.status("burn"), 8, 10.0, 3); // stacks (one instance), keeps the stronger power
    REQUIRE(set.active().size() == 1);
    CHECK(set.active()[0].stacks == 2);
    set.apply(*db.status("burn"), 8, 10.0, 3);
    set.apply(*db.status("burn"), 8, 10.0, 3);
    CHECK(set.active()[0].stacks == 3); // capped

    std::vector<StatusTick> ticks;
    std::vector<ActiveStatus> expired;
    set.update(0.5, ticks, expired);
    CHECK(ticks.empty());
    set.update(0.5, ticks, expired);
    REQUIRE(ticks.size() == 1);
    CHECK(ticks[0].amount == doctest::Approx((5 + 0.1 * 50) * 3));
    ticks.clear();
    for (int i = 0; i < 3; ++i) set.update(1.0, ticks, expired);
    CHECK(ticks.size() == 3); // 4 ticks over the 4 s duration in total
    REQUIRE(expired.size() == 1);
    CHECK(set.active().empty());

    // Per-caster statuses keep one instance per caster.
    set.apply(*db.status("bleed"), 1, 0, 1);
    set.apply(*db.status("bleed"), 2, 0, 1);
    set.apply(*db.status("bleed"), 1, 0, 1);
    CHECK(set.active().size() == 2);
    CHECK(set.remove("bleed", 1));
    CHECK(set.active().size() == 1);
    CHECK(set.purge(true) == 1);

    // Shields soak damage, and go when used up.
    set.apply(*db.status("ward"), 3, 15.0, 1); // 20 + 15
    CHECK(set.absorb(10) == doctest::Approx(0));
    CHECK(set.absorb(40) == doctest::Approx(15));
    ticks.clear();
    expired.clear();
    set.update(0.05, ticks, expired);
    CHECK(expired.size() == 1);

    // Control and stat modifiers.
    set.apply(*db.status("stun"), 4, 0, 1);
    CHECK(set.stunned());
    CHECK(set.rooted());
    CHECK(set.silenced());
    set.apply(*db.status("slow"), 4, 0, 1);
    set.apply(*db.status("rage"), 4, 0, 1);
    StatMap stats{{"move_speed", 1.0}, {"damage", 10}};
    set.modify(stats);
    CHECK(stats["move_speed"] == doctest::Approx(0.6));
    CHECK(stats["damage"] == doctest::Approx(17.5)); // (10 + 4) × 1.25
    set.apply(*db.status("taunt"), 42, 0, 1);
    CHECK(set.taunter() == 42);
    const u32 v = set.version();
    set.update(1.2, ticks, expired);
    CHECK(set.version() != v); // the stun ended
    CHECK_FALSE(set.stunned());

    // Healing over time ticks as healing.
    StatusSet h;
    h.apply(*db.status("renew"), 9, 0, 1);
    ticks.clear();
    h.update(1.0, ticks, expired);
    REQUIRE(ticks.size() == 1);
    CHECK(ticks[0].heals);
    CHECK(ticks[0].amount == doctest::Approx(8));
}

TEST_CASE("Combat: position history and rewind limits")
{
    PositionHistory h;
    CHECK_FALSE(h.at(10));
    for (u32 t = 100; t < 140; ++t) h.record(t, {static_cast<float>(t), 0, 0}, 0.0f);
    CHECK(h.at(130)->x == doctest::Approx(130));
    CHECK(h.at(139)->x == doctest::Approx(139));
    CHECK(h.at(200)->x == doctest::Approx(139));                         // future: newest
    CHECK(h.at(100)->x == doctest::Approx(140 - PositionHistory::kSize)); // older than kept: oldest

    CHECK(rewindTick(100, 98) == 98);
    CHECK(rewindTick(100, 80) == 95); // capped at 5 ticks (250 ms)
    CHECK(rewindTick(100, 120) == 100);
    CHECK(rewindTick(3, 0, 5) == 0);
}

TEST_CASE("Combat data: classes, abilities, progression and validation")
{
    std::vector<std::string> errors;
    const auto db = parseDb(R"({
        "progression": { "level_cap": 4, "spec_level": 3, "xp_to_next": [100, 200, 300] },
        "classes": [
          { "id": "fighter", "tier": 1, "resource": "stamina", "stats": { "max_health": 120, "damage": 4 },
            "per_level": { "max_health": 10 }, "abilities": [ { "level": 1, "ability": "strike" }, { "level": 2, "ability": "cleave" } ] },
          { "id": "berserker", "tier": 2, "parent": "fighter", "unlock_level": 3, "stats": { "damage": 3 },
            "abilities": [ { "level": 3, "ability": "whirlwind" } ] }
        ],
        "abilities": [
          { "id": "strike", "kind": "melee_arc", "power": 6, "coeff": 1, "weapon": "melee" },
          { "id": "cleave", "kind": "melee_arc", "arc": 140, "resource": "stamina", "cost": 20, "cooldown": 6 },
          { "id": "whirlwind", "kind": "self_aoe", "radius": 4, "channel": 2, "tick_interval": 0.5, "statuses": ["bleed"] }
        ],
        "statuses": [ { "id": "bleed", "duration": 4, "tick_interval": 1, "tick_power": 2 } ]
    })",
        errors);
    CHECK(errors.empty());
    CHECK(db.progression().xpFor(1) == 100);
    CHECK(db.progression().xpFor(3) == 300);
    CHECK(db.progression().xpFor(4) == 0); // at the cap
    REQUIRE(db.starters().size() == 1);
    REQUIRE(db.specializations("fighter").size() == 1);
    const auto st = db.classStats("fighter", "berserker", 3);
    CHECK(st.at("max_health") == doctest::Approx(140));
    CHECK(st.at("damage") == doctest::Approx(7));
    CHECK(db.knownAbilities("fighter", "", 1).size() == 1);
    CHECK(db.knownAbilities("fighter", "", 2).size() == 2);
    CHECK(db.knownAbilities("fighter", "berserker", 3).size() == 3);
    CHECK(db.abilityByHash(ItemDatabase::hashId("cleave")) == db.ability("cleave"));

    auto bad = [](const char* json)
    {
        std::vector<std::string> e;
        parseDb(json, e);
        return !e.empty();
    };
    CHECK(bad(R"({ "abilities": [ { "id": "x", "kind": "teleport" } ] })"));
    CHECK(bad(R"({ "abilities": [ { "id": "x", "kind": "projectile", "speed": 500 } ] })"));
    CHECK(bad(R"({ "abilities": [ { "id": "x", "kind": "self_aoe" } ] })"));              // no radius
    CHECK(bad(R"({ "abilities": [ { "id": "x", "kind": "self", "statuses": ["nope"] } ] })"));
    CHECK(bad(R"({ "abilities": [ { "id": "x", "kind": "self", "weapon": "wand" } ] })"));
    CHECK(bad(R"({ "abilities": [ { "id": "x", "kind": "self" }, { "id": "x", "kind": "self" } ] })"));
    CHECK(bad(R"({ "statuses": [ { "id": "x", "tick_interval": 0.1 } ] })"));
    CHECK(bad(R"({ "statuses": [ { "id": "x", "stacking": "sometimes" } ] })"));
    CHECK(bad(R"({ "progression": { "level_cap": 3, "spec_level": 2, "xp_to_next": [1, 2] },
                  "classes": [ { "id": "a", "tier": 2, "parent": "nobody", "unlock_level": 2 } ] })"));
    CHECK(bad(R"({ "progression": { "level_cap": 3, "spec_level": 2, "xp_to_next": [1] },
                  "classes": [ { "id": "a" } ] })")); // wrong xp table length
    CHECK(bad(R"({ "creatures": [ { "id": "c", "windup": 2, "attack_interval": 1 } ] })"));
    CHECK(bad("not json"));
}

TEST_CASE("Combat: dot_resist shortens damage over time, and nothing else (Stage 14 milestone 8)")
{
    std::vector<std::string> errors;
    const auto db = parseDb(R"({
        "statuses": [
          { "id": "burn", "duration": 8, "tick_interval": 1, "tick_power": 5, "stacking": "stack", "max_stacks": 3 },
          { "id": "sting", "duration": 6, "tick_interval": 1, "tick_coeff": 0.5 },
          { "id": "renew", "harmful": false, "duration": 6, "tick_interval": 1, "tick_power": 8, "tick_heals": true },
          { "id": "stun", "duration": 2, "stun": true },
          { "id": "root", "duration": 2, "root": true },
          { "id": "slow", "duration": 3, "percent": { "move_speed": -0.4 } }
        ]
    })",
        errors);
    REQUIRE(errors.empty());

    CHECK(ticksDamage(*db.status("burn")));
    CHECK(ticksDamage(*db.status("sting"))); // a coefficient alone counts
    CHECK_FALSE(ticksDamage(*db.status("renew")));
    CHECK_FALSE(ticksDamage(*db.status("stun")));
    CHECK_FALSE(ticksDamage(*db.status("root")));
    CHECK_FALSE(ticksDamage(*db.status("slow")));

    CHECK(dotDurationScale({}) == doctest::Approx(1.0));
    CHECK(dotDurationScale({{"dot_resist", 0.25}}) == doctest::Approx(0.75));
    CHECK(dotDurationScale({{"dot_resist", 0.9}}) == doctest::Approx(1.0 - kMaxDotResist)); // capped
    CHECK(dotDurationScale({{"dot_resist", -0.5}}) == doctest::Approx(1.0));                // never longer

    // The scale sets the duration, and a refresh or a new stack uses it again; ticks still come
    // every second for the same damage.
    StatusSet set;
    CHECK(set.apply(*db.status("burn"), 7, 10.0, 3, 0.75));
    REQUIRE(set.active().size() == 1);
    CHECK(set.active()[0].remaining == doctest::Approx(6.0));
    CHECK(set.active()[0].nextTick == doctest::Approx(1.0));
    std::vector<StatusTick> ticks;
    std::vector<ActiveStatus> expired;
    set.update(3.0, ticks, expired);
    set.apply(*db.status("burn"), 7, 10.0, 3, 0.75);
    CHECK(set.active()[0].stacks == 2);
    CHECK(set.active()[0].remaining == doctest::Approx(6.0));
    set.apply(*db.status("stun"), 7, 0.0, 3); // the default scale
    CHECK(set.active()[1].remaining == doctest::Approx(2.0));
}
