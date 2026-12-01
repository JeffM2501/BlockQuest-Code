// GameServer, Stage 4 characters: class, specialization, level and XP, the abilities they grant,
// and the character file (ADR-0018) that also holds the action bar (ADR-0015).
// See docs/CLASSES_AND_ABILITIES.md.
#include "bq/sim/GameServer.h"

#include "bq/core/Log.h"
#include "bq/items/Crafting.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace bq::sim {

namespace {

net::ActionResult fail(const net::PlayerAction& a, std::string msg) { return {a.requestId, false, std::move(msg)}; }
net::ActionResult done(const net::PlayerAction& a, std::string msg = {}) { return {a.requestId, true, std::move(msg)}; }

std::optional<std::string> readFile(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// Weapon basic attacks every character knows.
constexpr const char* kBasics[] = {"strike", "shoot", "bolt"};

} // namespace

// What goes on a fresh bar: known abilities, minus weapon basics for weapons not equipped.
static std::vector<const AbilityDef*> barAbilities(const std::vector<const AbilityDef*>& known, const Inventory& inv, const ItemDatabase& items) {
    std::vector<const AbilityDef*> out;
    for (const AbilityDef* a : known)
        if ((a->id != "shoot" && a->id != "bolt") || hasWeaponFor(inv, items, a->weapon)) out.push_back(a);
    return out;
}

// ---- persistence ------------------------------------------------------------------------------

std::filesystem::path GameServer::characterPath(const std::filesystem::path& dir, const std::string& name) const {
    // Names are player-chosen: keep a safe file name (letters, digits, - and _).
    std::string file;
    for (char ch : name.substr(0, 48)) file += (std::isalnum(static_cast<unsigned char>(ch)) || ch == '-' || ch == '_') ? ch : '_';
    if (file.empty()) file = "player";
    return dir / (file + ".json");
}

void GameServer::loadCharacter(Player& p) {
    const CombatDatabase& cdb = m_content.combat;
    p.barSent = false;
    p.characterSent = false;
    std::optional<ActionBar> bar;
    bool found = false;
    if (auto it = m_characters.find(p.name); it != m_characters.end()) {
        p.cls = it->second.cls;
        p.spec = it->second.spec;
        p.level = it->second.level;
        p.xp = it->second.xp;
        bar = it->second.bar;
        found = true;
    } else if (!m_cfg.characterDir.empty()) {
        if (auto text = readFile(characterPath(m_cfg.characterDir, p.name))) {
            const auto j = nlohmann::json::parse(*text, nullptr, false);
            if (!j.is_discarded() && j.is_object()) {
                p.cls = j.value("class", std::string());
                p.spec = j.value("spec", std::string());
                p.level = j.value("level", 1);
                p.xp = j.value("xp", 0u);
                if (j.contains("action_bar")) bar = actionBarFromJson(j["action_bar"].dump(), m_content.items, &cdb);
                found = true;
                BQ_LOG_INFO("server", "{}: character loaded ({} {} level {})", p.name, p.cls.empty() ? "no class" : p.cls, p.spec, p.level);
            } else {
                BQ_LOG_WARN("server", "{}: unreadable character file, starting fresh", p.name);
            }
        }
    }
    if (!found && !m_cfg.legacyActionBarDir.empty())
        if (auto text = readFile(characterPath(m_cfg.legacyActionBarDir, p.name))) {
            bar = actionBarFromJson(*text, m_content.items, &cdb); // Stage 3 action bar: migrate
            if (bar) BQ_LOG_INFO("server", "{}: action bar migrated into the character file", p.name);
        }
    if (!found) p.level = std::max(1, m_cfg.startLevel);

    // Whatever was saved must still make sense with today's data.
    const ClassDef* c = cdb.cls(p.cls);
    if (!c || c->tier != 1) p.cls.clear(), p.spec.clear();
    const ClassDef* s = cdb.cls(p.spec);
    if (!s || s->parent != p.cls) p.spec.clear();
    p.level = std::clamp(p.level, 1, cdb.progression().levelCap);
    recomputeKnown(p);
    if (bar) {
        p.bar = *bar;
    } else {
        p.bar = defaultActionBar(p.inv, m_content.items, barAbilities(p.known, p.inv, m_content.items));
        saveCharacter(p);
    }
}

void GameServer::saveCharacter(const Player& p) {
    m_characters[p.name] = {p.cls, p.spec, p.level, p.xp, p.bar};
    if (m_cfg.characterDir.empty()) return;
    nlohmann::json j{{"version", 1}, {"class", p.cls}, {"spec", p.spec}, {"level", p.level}, {"xp", p.xp},
                     {"action_bar", nlohmann::json::parse(actionBarToJson(p.bar))}};
    std::error_code ec;
    std::filesystem::create_directories(m_cfg.characterDir, ec);
    const auto path = characterPath(m_cfg.characterDir, p.name);
    const auto tmp = std::filesystem::path(path).concat(".tmp");
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f << j.dump(2);
        if (!f) {
            BQ_LOG_WARN("server", "{}: could not write {}", p.name, tmp.generic_string());
            return;
        }
    }
    std::filesystem::rename(tmp, path, ec); // replace in one step so a crash never leaves half a file
    if (ec) BQ_LOG_WARN("server", "{}: could not save character: {}", p.name, ec.message());
}

// ---- class, level, abilities ------------------------------------------------------------------

void GameServer::recomputeKnown(Player& p) {
    const CombatDatabase& cdb = m_content.combat;
    p.known.clear();
    for (const char* id : kBasics)
        if (const AbilityDef* a = cdb.ability(id)) p.known.push_back(a);
    if (!p.cls.empty())
        for (const AbilityDef* a : cdb.knownAbilities(p.cls, p.spec, p.level))
            if (std::find(p.known.begin(), p.known.end(), a) == p.known.end()) p.known.push_back(a);
    p.characterSent = false;
}

StatMap GameServer::baseStatsFor(const Player& p) const {
    StatMap s = m_content.config.playerStats;
    if (!p.cls.empty())
        for (const auto& [k, v] : m_content.combat.classStats(p.cls, p.spec, p.level)) s[k] += v;
    return s;
}

void GameServer::setLevel(Player& p, int level) {
    const auto& prog = m_content.combat.progression();
    level = std::clamp(level, 1, prog.levelCap);
    const int before = p.level;
    p.level = level;
    if (level != before) p.xp = 0;
    recomputeKnown(p);
    if (addAbilitiesToBar(p.bar, barAbilities(p.known, p.inv, m_content.items)) > 0) p.barSent = false;
    p.statsDirty = true;
    if (Combatant* c = combatantOf(p.id)) c->level = level;
    for (int l = before + 1; l <= level; ++l)
        m_events.emit(GameEvent::OnClassLevelUp, {{"player", static_cast<double>(p.id)}, {"class", p.spec.empty() ? p.cls : p.spec}, {"level", static_cast<double>(l)}});
    saveCharacter(p);
}

void GameServer::grantXp(Player& p, u32 xp) {
    const auto& prog = m_content.combat.progression();
    if (p.cls.empty() || p.level >= prog.levelCap || xp == 0) return;
    p.xp += xp;
    int level = p.level;
    u32 left = p.xp;
    while (level < prog.levelCap && left >= prog.xpFor(level)) {
        left -= prog.xpFor(level);
        ++level;
    }
    if (level != p.level) {
        setLevel(p, level);
        p.xp = level >= prog.levelCap ? 0 : left;
        message(p, "Level " + std::to_string(level) + "!");
        if (p.spec.empty() && level >= prog.specLevel) message(p, "You can choose a specialization (Character window, P).");
        if (Combatant* c = combatantOf(p.id)) c->vitals.health = c->vitals.maxHealth; // a level-up heals
    }
    p.characterSent = false;
    saveCharacter(p);
}

void GameServer::sendCharacterState(Player& p) {
    p.characterSent = true;
    const auto& prog = m_content.combat.progression();
    net::CharacterState s;
    s.cls = p.cls.empty() ? 0 : ItemDatabase::hashId(p.cls);
    s.spec = p.spec.empty() ? 0 : ItemDatabase::hashId(p.spec);
    s.level = static_cast<u8>(std::clamp(p.level, 1, 255));
    s.xp = p.xp;
    s.xpToNext = prog.xpFor(p.level);
    if (p.cls.empty()) s.flags |= net::kCharNeedsClass;
    if (!p.cls.empty() && p.spec.empty() && p.level >= prog.specLevel && !m_content.combat.specializations(p.cls).empty()) s.flags |= net::kCharCanSpecialize;
    if (m_cfg.devCommands) s.flags |= net::kCharDevCommands;
    for (const AbilityDef* a : p.known) s.abilities.push_back(ItemDatabase::hashId(a->id));
    for (const auto& [a, until] : p.cooldownUntil)
        if (until > m_now) s.cooldowns.push_back({ItemDatabase::hashId(a->id), static_cast<f32>(until - m_now), static_cast<f32>(a->cooldown)});
    s.globalCooldown = static_cast<f32>(std::max(0.0, p.gcdUntil - m_now));
    m_host.send(p.clientId, net::Channel::Control, net::encode(s), true);
}

net::ActionResult GameServer::runCharacterAction(Player& p, const net::PlayerAction& a) {
    const CombatDatabase& cdb = m_content.combat;
    switch (a.kind) {
        case net::ActionKind::ChooseClass: {
            const ClassDef* c = cdb.cls(a.strAt(0));
            if (!c || c->tier != 1) return fail(a, "Unknown class");
            if (!p.cls.empty() && !m_cfg.devCommands) return fail(a, "You already have a class");
            const bool fresh = p.cls.empty();
            p.cls = c->id;
            p.spec.clear();
            if (!fresh) p.level = std::max(1, m_cfg.startLevel), p.xp = 0;
            setLevel(p, p.level);
            // A first class: its abilities go to the front of the bar.
            if (fresh) {
                ActionBar bar = defaultActionBar(p.inv, m_content.items, barAbilities(p.known, p.inv, m_content.items));
                // Keep anything the player already put on the bar that the default doesn't have.
                for (const auto& s : p.bar)
                    if (s.kind != BarKind::Empty && std::find(bar.begin(), bar.end(), s) == bar.end()) {
                        auto free = std::find_if(bar.begin(), bar.end(), [](const BarSlot& b) { return b.kind == BarKind::Empty; });
                        if (free != bar.end()) *free = s;
                    }
                p.bar = bar;
                p.barSent = false;
            }
            saveCharacter(p);
            return done(a, "You are now a " + c->name);
        }
        case net::ActionKind::ChooseSpec: {
            const ClassDef* s = cdb.cls(a.strAt(0));
            if (!s || s->parent != p.cls || p.cls.empty()) return fail(a, "That isn't a specialization of your class");
            if (p.level < s->unlockLevel) return fail(a, "Reach level " + std::to_string(s->unlockLevel) + " first");
            if (!p.spec.empty() && !m_cfg.devCommands) return fail(a, "You already chose a specialization");
            p.spec = s->id;
            setLevel(p, p.level);
            return done(a, "Specialized as " + s->name);
        }
        case net::ActionKind::SetLevel: {
            if (!m_cfg.devCommands) return fail(a, "Dev commands are off on this server");
            if (p.cls.empty()) return fail(a, "Choose a class first");
            setLevel(p, a.intAt(0, p.level));
            if (Combatant* c = combatantOf(p.id)) c->vitals.health = c->vitals.maxHealth;
            return done(a, "Level " + std::to_string(p.level));
        }
        case net::ActionKind::ResetClass: {
            if (!m_cfg.devCommands) return fail(a, "Dev commands are off on this server");
            p.cls.clear();
            p.spec.clear();
            p.level = std::max(1, m_cfg.startLevel);
            p.xp = 0;
            recomputeKnown(p);
            for (auto& s : p.bar) // abilities of the old class leave the bar
                if (s.kind == BarKind::Ability && std::find_if(p.known.begin(), p.known.end(), [&](const AbilityDef* k) { return k->id == s.id; }) == p.known.end())
                    s = {};
            p.barSent = false;
            p.statsDirty = true;
            if (Combatant* c = combatantOf(p.id)) c->level = p.level;
            saveCharacter(p);
            return done(a, "Class reset");
        }
        default: break;
    }
    return fail(a, "unknown action");
}

} // namespace bq::sim
