// Character window (P), class picker and the abilities & actions window (K) in the game UI
// (Stage 6B). Abilities and actions are draggable slots ("abil.<id>", "act.<id>") that drop onto
// the action bar.
#include "ClientApp.h"

#include "ui/UiHelpers.h"

#include <algorithm>
#include <chrono>
#include <format>

namespace bq::client
{

namespace
{
ui::Color opaque(u32 rgba, float shade = 1.0f)
{
    auto c = [&](int shift)
    { return static_cast<u32>(std::clamp(static_cast<float>((rgba >> shift) & 0xFF) * shade, 0.0f, 255.0f)); };
    return (c(24) << 24) | (c(16) << 16) | (c(8) << 8) | 0xFFu;
}
} // namespace

void ClientApp::bindCharacterUi()
{
    if (ui::Node* r = m_ui.screen("character"))
    {
        if (ui::Node* b = r->find("char.close")) b->onClick = [this]
        { m_game.showCharacter = false; };
        for (const char* t : {"character", "talents", "skills", "reputation", "guilds", "achievements"}) // Stage 10: tabs (Stage 11: reputation; 12: guilds; 14: talents; 15: achievements)
            if (ui::Node* b = r->find(std::string("char.tab.") + t)) b->onClick = [this, t]
            { m_uiCache.charTab = t; };
        if (ui::Node* body = r->find("char.body")) body->userText.clear();
    }
    if (ui::Node* r = m_ui.screen("class_picker"))
    {
        if (ui::Node* b = r->find("picker.close")) b->onClick = [this]
        { m_game.classPickerDismissed = true; };
        if (ui::Node* l = r->find("picker.list")) l->userText.clear();
    }
    if (ui::Node* r = m_ui.screen("actions"))
    {
        if (ui::Node* b = r->find("actions.close")) b->onClick = [this]
        { m_game.showActions = false; };
        if (ui::Node* l = r->find("actions.list")) l->userText.clear();
    }
}

void ClientApp::updateCharacterUi()
{
    const CombatDatabase& cdb = m_content.combat;
    auto firstFree = [this]
    {
        for (int i = 0; m_game.bar && i < kActionBarSlots; ++i)
            if ((*m_game.bar)[static_cast<size_t>(i)].kind == BarKind::Empty) return i;
        return -1;
    };

    // ---- class picker ----
    const bool needClass = m_game.character && (m_game.character->flags & net::kCharNeedsClass) && !m_game.classPickerDismissed && !m_bench.observe; // the load test's observer never picks
    m_ui.show("class_picker", needClass);
    if (needClass)
        if (ui::Node* r = m_ui.screen("class_picker"))
        {
            if (ui::Node* intro = r->find("picker.intro"))
                intro->text = std::format("Pick a starter class. At level {} you'll choose its path, and at level {} a specialization in it.", cdb.progression().specLevel,
                    cdb.progression().spec2Level);
            if (ui::Node* list = r->find("picker.list"); list && uih::changed(*list, "classes"))
                for (const ClassDef* c : cdb.starters())
                {
                    auto row = uih::row(12);
                    row->cross = ui::Align::Start;
                    auto b = uih::button(c->name, [this, id = c->id]
                    {
                        sendAction(net::ActionKind::ChooseClass, {}, {id});
                    });
                    b->size = {150, 44};
                    b->fontOverride = "title";
                    row->add(std::move(b));
                    auto text = uih::column(2);
                    auto desc = uih::wrapped(c->description, 430);
                    desc->color = 0x3A2A18FF; // ink on parchment
                    text->add(std::move(desc));
                    std::string specs = "Paths: ";
                    for (const ClassDef* sp : cdb.specializations(c->id)) specs += sp->name + "   ";
                    text->add(uih::label(specs, "small", 0x6A4A20FF));
                    row->add(std::move(text));
                    list->add(std::move(row));
                }
        }

    // ---- character window ----
    m_ui.show("character", m_game.showCharacter);
    if (m_game.showCharacter)
        if (ui::Node* r = m_ui.screen("character"); r && r->find("char.body") && r->find("char.look"))
        {
            ui::Node& body = *r->find("char.body");
            ui::Node& look = *r->find("char.look");
            const bool skillsTab = m_uiCache.charTab != "character"; // Skills or Reputation: no face preview
            for (const char* t : {"character", "talents", "skills", "reputation", "guilds", "achievements"})
                if (ui::Node* b = r->find(std::string("char.tab.") + t)) b->style = m_uiCache.charTab == t ? "tab_active" : "tab";
            if (ui::Node* side = r->find("char.side")) side->visible = !skillsTab;
            // Two columns that scroll past this height, so the window fits the screen: it starts
            // 90 px down and keeps clear of the action bar at the bottom.
            const float maxH = std::clamp(m_ui.logicalSize().y - 280.0f, 180.0f, 640.0f);
            body.maxSize.y = maxH;
            ui::Node* portrait = r->find("char.portrait");
            // The appearance list shares its column with the face preview above it.
            look.maxSize.y = std::max(120.0f, maxH - (portrait ? portrait->size.y + look.parent->spacing : 0.0f));
            if (skillsTab)
            {
                body.maxSize.y = std::clamp(m_ui.logicalSize().y - 280.0f, 180.0f, 640.0f);
                if (m_uiCache.charTab == "reputation") buildReputationTab(body);
                else if (m_uiCache.charTab == "talents") buildTalentsTab(body);
                else if (m_uiCache.charTab == "guilds") buildGuildsTab(body);
                else if (m_uiCache.charTab == "achievements") buildAchievementsTab(body);
                else buildSkillsTab(body);
            }
            else
            {
                std::string key = "none";
                if (m_game.character)
                {
                    const auto& ch = *m_game.character;
                    key = std::format("{}:{}:{}:{}:{}:{}:{}", ch.cls, ch.spec, ch.level, ch.xp, ch.flags, ch.abilities.size(), m_game.classPickerDismissed);
                }
                if (m_localLook)
                    key += std::format("|{:x}:{:x}:{:x}:{:x}:{:x}:{:x}:{:x}:{:x}:{:x}:{:x}:{:x}:{:x}:{:x}:{:x}:{:x}:{:x}:{:x}:{:x}:{:x}:{:x}",
                        m_localLook->bodyType, m_localLook->skinColor, m_localLook->hairColor, m_localLook->eyeColor,
                        m_localLook->accentColor, m_localLook->primaryColor, m_localLook->secondaryColor, m_localLook->complexion,
                        m_localLook->marking, m_localLook->eyes, m_localLook->brows, m_localLook->mouth, m_localLook->facialHair,
                        m_localLook->hair, m_localLook->accessory ^ (m_localLook->accessory2 * 2654435761u),
                        m_localLook->top, m_localLook->hands, m_localLook->waist, m_localLook->legs, m_localLook->feet);
                if (uih::changed(body, key))
                {
                    look.clearChildren();
                    if (!m_game.character) body.add(uih::label("Waiting for the server...", "small"));
                    else
                    {
                        const auto& ch = *m_game.character;
                        const ClassDef* cls = cdb.classByHash(ch.cls);
                        const ClassDef* spec = cdb.classByHash(ch.spec);
                        // The chosen line: tier 2, then tier 3 (Stage 14). `spec` is the deepest.
                        const auto line = cls && spec ? cdb.lineage(cls->id, spec->id) : std::vector<const ClassDef*>{};
                        std::string lineText;
                        for (const ClassDef* c : line) lineText += "  -  " + c->name;
                        body.add(uih::label(std::format("{}  -  level {}{}", cls ? cls->name : std::string("No class yet"), ch.level, lineText), "heading"));
                        if (ch.xpToNext > 0) body.add(uih::bar(static_cast<float>(ch.xp) / static_cast<float>(ch.xpToNext), 0x7B4FB8FF, std::format("{} / {} XP", ch.xp, ch.xpToNext), {500, 16}));
                        else body.add(uih::label("Maximum level", "small"));
                        if (!cls) body.add(uih::button("Choose a class...", [this]
                        { m_game.classPickerDismissed = false; }));
                        if (ch.flags & net::kCharCanSpecialize)
                        {
                            // Tier 2 under the class, or tier 3 under the chosen tier 2.
                            const std::string from = line.empty() ? (cls ? cls->id : std::string()) : line.back()->id;
                            body.add(uih::label(line.empty() ? "Choose your path" : "Choose a specialization", "heading"));
                            for (const ClassDef* sp : cdb.specializations(from))
                            {
                                auto row = uih::row(10);
                                auto b = uih::button(sp->name, [this, id = sp->id]
                                {
                                    sendAction(net::ActionKind::ChooseSpec, {}, {id});
                                });
                                b->size = {140, 36};
                                row->add(std::move(b));
                                row->add(uih::wrapped(sp->description, 360, "small"));
                                body.add(std::move(row));
                            }
                        }
                        body.add(uih::label("Abilities", "heading"));
                        for (u32 h : ch.abilities)
                            if (const AbilityDef* a = cdb.abilityByHash(h))
                            {
                                auto row = uih::row(10);
                                auto name = uih::label(a->name, "bold", opaque(a->color, 1.25f));
                                name->size.x = 150;
                                row->add(std::move(name));
                                row->add(uih::wrapped(a->description, 360, "small"));
                                body.add(std::move(row));
                            }
                        if (cls)
                        {
                            body.add(uih::label("Coming up", "heading"));
                            int shown = 0;
                            std::vector<const ClassDef*> granting{cls};
                            for (const ClassDef* c : line)
                            {
                                granting.push_back(c);
                                if (!c->kit.empty()) granting.push_back(cdb.kit(c->kit));
                            }
                            for (const ClassDef* c : granting)
                                if (c)
                                    for (const auto& g : c->abilities)
                                        if (g.level > ch.level && shown < 6)
                                            if (const AbilityDef* a = cdb.ability(g.ability))
                                            {
                                                body.add(uih::label(std::format("Level {}: {}", g.level, a->name), "small"));
                                                ++shown;
                                            }
                            if (line.empty() && ch.level < cdb.progression().specLevel)
                                body.add(uih::label(std::format("Level {}: choose your path", cdb.progression().specLevel), "small"));
                            if (line.size() < 2 && ch.level < cdb.progression().spec2Level)
                                body.add(uih::label(std::format("Level {}: choose a specialization", cdb.progression().spec2Level), "small"));
                        }
                    }
                // ---- Appearance customizer (works both online & offline) ----
                    if (const model::SpeciesAppearanceDef* sp = m_content.appearance.species("humanoid"))
                    {
                        if (!m_localLook) m_localLook = m_content.appearance.defaultLook("humanoid");
                        const model::CharacterLook cur = *m_localLook;
                    // The live preview: redrawn whenever the look changes (the key above holds it).
                        if (portrait) portrait->image = lookPortrait(cur);
                        look.add(uih::label("Appearance", "heading"));

                        const model::BodyTypeDef* curBt = m_content.appearance.resolveBodyType(cur);
                        auto partName = [curBt](const std::vector<model::LayerPartDef>& list, u32 h, bool allowNone) -> std::string
                        {
                            if (h == 0u && allowNone) return "None";
                            for (const auto& p : list)
                                if (p.hash == h && p.compatibleWith(curBt)) return p.displayName;
                            for (const auto& p : list)
                                if (p.playerChoice && p.compatibleWith(curBt)) return p.displayName;
                            return "None";
                        };
                        auto cyclePart = [this](const std::vector<model::LayerPartDef>& list, bool allowNone, u32 model::CharacterLook::* field, int dir)
                        {
                            if (!m_localLook) return;
                            model::CharacterLook next = *m_localLook;
                            const model::BodyTypeDef* bt = m_content.appearance.resolveBodyType(next);
                            std::vector<u32> vals;
                            if (allowNone) vals.push_back(0u);
                            for (const auto& p : list)
                                if (p.playerChoice && p.compatibleWith(bt)) vals.push_back(p.hash);
                            if (vals.empty()) return;
                            size_t idx = 0;
                            for (size_t i = 0; i < vals.size(); ++i)
                                if (vals[i] == next.*field) idx = i;
                            idx = (idx + vals.size() + static_cast<size_t>(dir)) % vals.size();
                            next.*field = vals[idx];
                            applyLocalLook(next);
                        };
                        auto bodyTypeName = [](const std::vector<model::BodyTypeDef>& list, u32 h) -> std::string
                        {
                            for (const auto& b : list)
                                if (b.hash == h) return b.displayName;
                            return list.empty() ? "Default" : list.front().displayName;
                        };
                        auto cycleBodyType = [this](const std::vector<model::BodyTypeDef>& list, int dir)
                        {
                            if (!m_localLook || list.empty()) return;
                            model::CharacterLook next = *m_localLook;
                            size_t idx = 0;
                            for (size_t i = 0; i < list.size(); ++i)
                                if (list[i].hash == next.bodyType) idx = i;
                            idx = (idx + list.size() + static_cast<size_t>(dir)) % list.size();
                            next.bodyType = list[idx].hash;
                            applyLocalLook(next);
                        };
                        auto cycleColor = [this](const std::vector<u32>& pal, u32 model::CharacterLook::* field, int dir)
                        {
                            if (!m_localLook || pal.empty()) return;
                            model::CharacterLook next = *m_localLook;
                            size_t idx = 0;
                            for (size_t i = 0; i < pal.size(); ++i)
                                if (pal[i] == next.*field) idx = i;
                            idx = (idx + pal.size() + static_cast<size_t>(dir)) % pal.size();
                            next.*field = pal[idx];
                            applyLocalLook(next);
                        };
                        auto addPartRow = [&](const char* title, const std::vector<model::LayerPartDef>& list, bool allowNone,
                                              u32 model::CharacterLook::* field)
                        {
                            bool anyCompatible = false;
                            for (const auto& p : list)
                                if (p.playerChoice && p.compatibleWith(curBt))
                                {
                                    anyCompatible = true;
                                    break;
                                }
                            if (!anyCompatible) return;
                            auto row = uih::row(8);
                            auto lbl = uih::label(title, "bold");
                            lbl->size.x = 120;
                            row->add(std::move(lbl));
                            auto prev = uih::button("<", [cyclePart, &list, allowNone, field]
                            { cyclePart(list, allowNone, field, -1); });
                            prev->size = {32, 26};
                            row->add(std::move(prev));
                            auto val = uih::label(partName(list, cur.*field, allowNone), "small");
                            val->size.x = 150;
                            row->add(std::move(val));
                            auto next = uih::button(">", [cyclePart, &list, allowNone, field]
                            { cyclePart(list, allowNone, field, +1); });
                            next->size = {32, 26};
                            row->add(std::move(next));
                            look.add(std::move(row));
                        };
                        auto addColorRow = [&](const char* title, const std::vector<u32>& pal, u32 model::CharacterLook::* field)
                        {
                            auto row = uih::row(8);
                            auto lbl = uih::label(title, "bold");
                            lbl->size.x = 120;
                            row->add(std::move(lbl));
                            auto prev = uih::button("<", [cycleColor, &pal, field]
                            { cycleColor(pal, field, -1); });
                            prev->size = {32, 26};
                            row->add(std::move(prev));
                            auto swatch = uih::node(ui::NodeType::Slot, "slot");
                            swatch->size = {150, 24};
                            swatch->color = opaque(cur.*field);
                            row->add(std::move(swatch));
                            auto next = uih::button(">", [cycleColor, &pal, field]
                            { cycleColor(pal, field, +1); });
                            next->size = {32, 26};
                            row->add(std::move(next));
                            look.add(std::move(row));
                        };

                        if (!sp->bodyTypes.empty())
                        {
                            auto row = uih::row(8);
                            auto lbl = uih::label("Body Type", "bold");
                            lbl->size.x = 120;
                            row->add(std::move(lbl));
                            auto prev = uih::button("<", [cycleBodyType, sp]
                            { cycleBodyType(sp->bodyTypes, -1); });
                            prev->size = {32, 26};
                            row->add(std::move(prev));
                            auto val = uih::label(bodyTypeName(sp->bodyTypes, cur.bodyType), "small");
                            val->size.x = 150;
                            row->add(std::move(val));
                            auto next = uih::button(">", [cycleBodyType, sp]
                            { cycleBodyType(sp->bodyTypes, +1); });
                            next->size = {32, 26};
                            row->add(std::move(next));
                            look.add(std::move(row));
                        }
                        addColorRow("Skin Tone", sp->skinPalette, &model::CharacterLook::skinColor);
                        addPartRow("Eyes", sp->eyes, false, &model::CharacterLook::eyes);
                        addColorRow("Eye Color", sp->eyePalette, &model::CharacterLook::eyeColor);
                        addPartRow("Eyebrows", sp->brows, true, &model::CharacterLook::brows);
                        addPartRow("Mouth", sp->mouth, false, &model::CharacterLook::mouth);
                        addPartRow("Hair Style", sp->hair, true, &model::CharacterLook::hair);
                        addColorRow("Hair Color", sp->hairPalette, &model::CharacterLook::hairColor);
                        addPartRow("Facial Hair", sp->facialHair, true, &model::CharacterLook::facialHair);
                        addPartRow("Complexion", sp->complexion, true, &model::CharacterLook::complexion);
                        addPartRow("Markings", sp->marking, true, &model::CharacterLook::marking);
                        addPartRow("Accessory 1", sp->accessory, true, &model::CharacterLook::accessory);
                        addPartRow("Accessory 2", sp->accessory, true, &model::CharacterLook::accessory2);
                        addColorRow("Accent Color", sp->accentPalette, &model::CharacterLook::accentColor);

                        if (!sp->top.empty() || !sp->hands.empty() || !sp->waist.empty() || !sp->legs.empty() || !sp->feet.empty())
                        {
                            look.add(uih::label("Outfit", "heading"));
                            if (!sp->top.empty()) addPartRow("Tunic / Top", sp->top, true, &model::CharacterLook::top);
                            if (!sp->primaryPalette.empty()) addColorRow("Tunic Color", sp->primaryPalette, &model::CharacterLook::primaryColor);
                            if (!sp->hands.empty()) addPartRow("Gloves & Wraps", sp->hands, true, &model::CharacterLook::hands);
                            if (!sp->waist.empty()) addPartRow("Belt", sp->waist, true, &model::CharacterLook::waist);
                            if (!sp->legs.empty()) addPartRow("Trousers", sp->legs, true, &model::CharacterLook::legs);
                            if (!sp->secondaryPalette.empty()) addColorRow("Trouser Color", sp->secondaryPalette, &model::CharacterLook::secondaryColor);
                            if (!sp->feet.empty()) addPartRow("Boots", sp->feet, true, &model::CharacterLook::feet);
                        }

                        auto randBtn = uih::button("Randomize Look", [this]
                        {
                            static u32 s_randCounter = 1;
                            applyLocalLook(m_content.appearance.randomLook("humanoid", ++s_randCounter * 2654435761u ^ static_cast<u32>(m_frameTime * 1000.0)));
                        });
                        randBtn->size = {160, 32};
                        look.add(std::move(randBtn));
                    }
                }
            } // character tab
        }

    // ---- abilities & actions ----
    m_ui.show("actions", m_game.showActions);
    if (m_game.showActions)
        if (ui::Node* r = m_ui.screen("actions"); r && r->find("actions.list"))
        {
            ui::Node& list = *r->find("actions.list");
            const std::string key = m_game.character ? std::to_string(m_game.character->abilities.size()) + ":" + std::to_string(m_game.character->cls) : "-";
            if (uih::changed(list, key))
            {
                auto entry = [&](std::string id, const std::string& name, const std::string& desc, u32 color, const std::string& icon, bool ability)
                {
                    auto row = uih::row(10);
                    auto s = uih::node(ui::NodeType::Slot, "slot");
                    s->id = (ability ? "abil." : "act.") + id;
                    s->size = {44, 44};
                    s->color = opaque(color);
                    s->icon = icon;
                    for (size_t k = 0; k < name.size() && s->text.size() < 2; ++k)
                        if (k == 0 || name[k - 1] == ' ') s->text += name[k];
                    s->tooltip = name;
                    s->onClick = [this, firstFree, id, ability]
                    {
                        if (const int free = firstFree(); free >= 0) setBarSlot(free, ability ? BarKind::Ability : BarKind::Action, id);
                        else toast("The action bar is full: right click a button to clear it", true);
                    };
                    row->add(std::move(s));
                    auto text = uih::column(0);
                    text->add(uih::label(name, "bold", opaque(color, 1.3f)));
                    text->add(uih::wrapped(desc, 420, "small"));
                    row->add(std::move(text));
                    list.add(std::move(row));
                };
                if (m_game.character && !m_game.character->abilities.empty())
                {
                    list.add(uih::label("Abilities", "heading"));
                    for (u32 h : m_game.character->abilities)
                        if (const AbilityDef* a = cdb.abilityByHash(h)) entry(a->id, a->name, a->description, a->color, a->icon, true);
                }
                list.add(uih::label("Actions", "heading"));
                for (const ActionDef& a : actionDefs()) entry(a.id, a.name, a.description, a.color, a.icon ? a.icon : "", false);
            }
        }
}

// The Skills tab (Stage 10; docs/SKILLS.md): each skill's level and XP bar, and what its next
// level opens up (nodes, recipes, part materials, upgrades); then the recipes learned from scrolls.
void ClientApp::buildSkillsTab(ui::Node& body)
{
    const SkillDatabase& sdb = m_content.skills;
    const ItemDatabase& db = m_content.items;
    std::string key = "skills";
    for (const auto& [id, xp] : m_game.skills.all()) key += "|" + id + std::to_string(xp);
    for (const auto& id : m_game.recipes) key += "|R" + id;
    if (!uih::changed(body, key)) return;
    if (sdb.empty())
    {
        body.add(uih::label("No skills in this game's data.", "small"));
        return;
    }
    // What each skill needs a level for: (level, what).
    auto unlocks = [&](const SkillDef& s)
    {
        std::vector<std::pair<int, std::string>> out;
        for (const auto& b : m_content.blocks)
            if (b.gather && b.gather->skill == s.id && !b.gather->drops.empty()) out.emplace_back(b.gather->minLevel, db.displayName(b.gather->drops.front().item));
        for (const auto& r : db.recipes())
            if (r.skill == s.id) out.emplace_back(r.minLevel, r.name);
        for (const auto& m : db.materials())
            if (std::find(s.materials.begin(), s.materials.end(), nameOf(m.category)) != s.materials.end()) out.emplace_back(sdb.tierLevel(m.tier), m.name + " parts");
        if (sdb.upgradeAward().skill == s.id)
            for (int step = 1; step <= kMaxUpgrade; ++step) out.emplace_back(sdb.upgradeLevel(step), std::format("upgrades to +{}", step));
        return out;
    };
    for (const char* kind : {"gathering", "crafting"})
    {
        body.add(uih::label(std::string(kind) == "gathering" ? "Gathering" : "Crafting", "heading"));
        for (const auto& s : sdb.skills())
        {
            if (s.kind != kind) continue;
            const u64 xp = m_game.skills.xp(s.id);
            const int level = sdb.levelOf(xp);
            auto row = uih::row(10);
            row->cross = ui::Align::Center;
            auto name = uih::label(s.name, "bold");
            name->size.x = 110;
            row->add(std::move(name));
            auto lv = uih::label(std::format("Level {}", level), "small");
            lv->size.x = 64;
            row->add(std::move(lv));
            if (level >= sdb.maxLevel()) row->add(uih::bar(1.0f, 0xD4AF37FF, "Max level", {320, 14}));
            else
            {
                const u64 into = xp - sdb.xpForLevel(level);
                const u32 need = sdb.xpToNext(level);
                row->add(uih::bar(need ? static_cast<float>(into) / static_cast<float>(need) : 0.0f, 0x4F8FB8FF, std::format("{} / {} XP", into, need), {320, 14}));
            }
            body.add(std::move(row));
            // The next level that opens something, and what.
            int next = 0;
            std::string what;
            for (const auto& [l, n] : unlocks(s))
                if (l > level && (next == 0 || l < next)) next = l;
            for (const auto& [l, n] : unlocks(s))
                if (l == next && what.find(n) == std::string::npos) what += (what.empty() ? "" : ", ") + n;
            if (next) body.add(uih::wrapped(std::format("Level {}: {}", next, what), 500, "small"));
        }
    }
    body.add(uih::wrapped("Each level above what a node or recipe needs makes you faster and luckier at it; far above it, it teaches you little.", 500, "small"));
    body.add(uih::label("Recipes learned", "heading"));
    if (m_game.recipes.empty()) body.add(uih::label("None yet: trainers sell recipe scrolls.", "small"));
    for (const auto& id : m_game.recipes)
        if (const RecipeDef* r = db.recipe(id)) body.add(uih::label(r->name, "small"));
}

// The Reputation tab (Stage 11; docs/FACTIONS.md#reputation): each faction players have a
// standing with, its tier and how far into it, and what it is.
void ClientApp::buildReputationTab(ui::Node& body)
{
    const FactionDatabase& fdb = m_content.factions;
    std::string key = "reputation";
    for (const auto& [id, s] : m_game.reputation) key += "|" + id + std::to_string(s);
    if (!uih::changed(body, key)) return;
    const auto tracked = fdb.tracked();
    if (tracked.empty())
    {
        body.add(uih::label("No factions in this game's data.", "small"));
        return;
    }
    // Hostile red, Neutral grey, Friendly green, Honored blue, Exalted gold (by place, for any tiers).
    static const ui::Color kTierColors[] = {0xC8403AFF, 0x9A9488FF, 0x46BE50FF, 0x4F8FB8FF, 0xD4AF37FF};
    const auto& tiers = fdb.tiers();
    body.add(uih::wrapped("Your standing with each faction. Killing their enemies and doing their work raises it; higher tiers bring better prices and more to buy and do.", 500, "small"));
    for (const FactionDef* f : tracked)
    {
        auto it = m_game.reputation.find(f->id);
        const i32 s = it == m_game.reputation.end() ? 0 : it->second;
        const size_t t = fdb.tierOf(s);
        const ui::Color color = kTierColors[std::min(t * (std::size(kTierColors) - 1) / std::max<size_t>(1, tiers.size() - 1), std::size(kTierColors) - 1)];
        auto row = uih::row(10);
        row->cross = ui::Align::Center;
        auto name = uih::label(f->name, "bold");
        name->size.x = 170;
        row->add(std::move(name));
        auto tier = uih::label(tiers[t].name, "small", color);
        tier->size.x = 70;
        row->add(std::move(tier));
        const i32 lo = tiers[t].from, hi = t + 1 < tiers.size() ? tiers[t + 1].from : fdb.maxStanding();
        const float fill = hi > lo ? static_cast<float>(s - lo) / static_cast<float>(hi - lo) : 1.0f;
        // The standing itself, and where the next tier starts (the bar fills across this tier).
        const std::string text = t + 1 < tiers.size() ? std::format("{} / {}", s, hi) : std::format("{}", s);
        row->add(uih::bar(std::clamp(fill, 0.0f, 1.0f), color, text, {240, 14}));
        body.add(std::move(row));
        if (!f->description.empty()) body.add(uih::wrapped(f->description, 500, "small"));
    }
}

// The Achievements tab (Stage 15 milestone 11; docs/ACHIEVEMENTS.md): points, the title worn
// (any earned title, or none), then one category at a time with progress bars and the dates
// they were done.
void ClientApp::buildAchievementsTab(ui::Node& body)
{
    const AchievementDatabase& adb = m_content.achievements;
    if (m_uiCache.achCategory.empty() && !adb.categories().empty()) m_uiCache.achCategory = adb.categories().front().id;
    std::string key = "achievements|" + m_uiCache.achCategory + "|" + m_game.title;
    for (const auto& [id, e] : m_game.achievements) key += std::format("|{}:{}:{}", id, e.progress, e.completed);
    if (!uih::changed(body, key)) return;
    if (adb.empty())
    {
        body.add(uih::label("No achievements in this game's data.", "small"));
        return;
    }
    auto done = [&](const AchievementDef& d)
    {
        auto it = m_game.achievements.find(d.id);
        return it != m_game.achievements.end() && it->second.completed > 0;
    };
    u32 points = 0, total = 0, count = 0;
    for (const auto& d : adb.all())
    {
        total += d.points;
        if (done(d)) points += d.points, ++count;
    }
    body.add(uih::label(std::format("{} points   {} of {} done", points, count, adb.all().size()), "heading"));

    // Titles: wear one you've earned, or none. Everyone near sees it under your name.
    auto titles = uih::row(4);
    titles->add(uih::label("Title:", "bold"));
    titles->add(uih::button("None", [this]
    { sendAction(net::ActionKind::SetTitle, {}, {std::string()}); }, m_game.title.empty() ? "tab_active" : "tab"));
    size_t earned = 0;
    for (const auto& d : adb.all())
    {
        if (d.title.empty() || !done(d)) continue;
        if (++earned > 8) break; // the rest wrap onto the next rows
        titles->add(uih::button(d.title, [this, t = d.title]
        { sendAction(net::ActionKind::SetTitle, {}, {t}); }, m_game.title == d.title ? "tab_active" : "tab"));
    }
    body.add(std::move(titles));
    if (earned > 8)
    {
        auto more = uih::row(4);
        size_t i = 0;
        for (const auto& d : adb.all())
            if (!d.title.empty() && done(d) && ++i > 8)
                more->add(uih::button(d.title, [this, t = d.title]
                { sendAction(net::ActionKind::SetTitle, {}, {t}); }, m_game.title == d.title ? "tab_active" : "tab"));
        body.add(std::move(more));
    }
    if (earned == 0) body.add(uih::wrapped("Some achievements give a title to wear under your name.", 500, "small"));

    auto cats = uih::row(4);
    for (const auto& c : adb.categories())
    {
        u32 n = 0, of = 0;
        for (const auto& d : adb.all())
            if (d.category == c.id) ++of, n += done(d) ? 1 : 0;
        cats->add(uih::button(std::format("{} {}/{}", c.name, n, of), [this, id = c.id]
        { m_uiCache.achCategory = id; }, m_uiCache.achCategory == c.id ? "tab_active" : "tab"));
    }
    body.add(std::move(cats));

    for (const auto& d : adb.all())
    {
        if (d.category != m_uiCache.achCategory) continue;
        auto it = m_game.achievements.find(d.id);
        const u32 progress = it == m_game.achievements.end() ? 0 : it->second.progress;
        const i64 when = it == m_game.achievements.end() ? 0 : it->second.completed;
        auto row = uih::row(10);
        row->cross = ui::Align::Center;
        auto name = uih::label(d.name, "bold", when ? 0xB8860BFF : 0);
        name->size.x = 190;
        row->add(std::move(name));
        auto pts = uih::label(std::format("{} pts", d.points), "small");
        pts->size.x = 50;
        row->add(std::move(pts));
        if (when)
        {
            const auto day = std::chrono::floor<std::chrono::days>(std::chrono::sys_seconds{std::chrono::seconds{when}});
            row->add(uih::bar(1.0f, 0xD4AF37FF, std::format("Done {:%Y-%m-%d}", day), {220, 14}));
        }
        else if (d.n > 1) row->add(uih::bar(static_cast<float>(progress) / static_cast<float>(d.n), 0x4F8FB8FF, std::format("{} / {}", progress, d.n), {220, 14}));
        else row->add(uih::bar(0.0f, 0x4F8FB8FF, "Not yet", {220, 14}));
        body.add(std::move(row));
        body.add(uih::wrapped(d.title.empty() ? d.text : d.text + "  Title: " + d.title, 500, "small"));
    }
}

} // namespace bq::client
