// Character window (P), class picker and the abilities & actions window (K) in the game UI
// (Stage 6B). Abilities and actions are draggable slots ("abil.<id>", "act.<id>") that drop onto
// the action bar.
#include "ClientApp.h"

#include "ui/UiHelpers.h"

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
                intro->text = std::format("Pick a starter class. At level {} you'll choose one of its three specializations.", cdb.progression().specLevel);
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
                    std::string specs = "Becomes: ";
                    for (const ClassDef* sp : cdb.specializations(c->id)) specs += sp->name + "   ";
                    text->add(uih::label(specs, "small", 0x6A4A20FF));
                    row->add(std::move(text));
                    list->add(std::move(row));
                }
        }

    // ---- character window ----
    m_ui.show("character", m_game.showCharacter);
    if (m_game.showCharacter)
        if (ui::Node* r = m_ui.screen("character"); r && r->find("char.body"))
        {
            ui::Node& body = *r->find("char.body");
            std::string key = "none";
            if (m_game.character)
            {
                const auto& ch = *m_game.character;
                key = std::format("{}:{}:{}:{}:{}:{}:{}", ch.cls, ch.spec, ch.level, ch.xp, ch.flags, ch.abilities.size(), m_game.classPickerDismissed);
            }
            if (uih::changed(body, key))
            {
                if (!m_game.character) body.add(uih::label("Waiting for the server...", "small"));
                else
                {
                    const auto& ch = *m_game.character;
                    const ClassDef* cls = cdb.classByHash(ch.cls);
                    const ClassDef* spec = cdb.classByHash(ch.spec);
                    body.add(uih::label(std::format("{}  -  level {}{}", cls ? cls->name : std::string("No class yet"), ch.level, spec ? "  -  " + spec->name : std::string()), "heading"));
                    if (ch.xpToNext > 0) body.add(uih::bar(static_cast<float>(ch.xp) / static_cast<float>(ch.xpToNext), 0x7B4FB8FF, std::format("{} / {} XP", ch.xp, ch.xpToNext), {500, 16}));
                    else body.add(uih::label("Maximum level", "small"));
                    if (!cls) body.add(uih::button("Choose a class...", [this]
                    { m_game.classPickerDismissed = false; }));
                    if (ch.flags & net::kCharCanSpecialize)
                    {
                        body.add(uih::label("Choose a specialization", "heading"));
                        for (const ClassDef* sp : cdb.specializations(cls ? cls->id : std::string()))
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
                        for (const ClassDef* c : {cls, spec})
                            if (c)
                                for (const auto& g : c->abilities)
                                    if (g.level > ch.level && shown < 6)
                                        if (const AbilityDef* a = cdb.ability(g.ability))
                                        {
                                            body.add(uih::label(std::format("Level {}: {}", g.level, a->name), "small"));
                                            ++shown;
                                        }
                        if (!spec && ch.level < cdb.progression().specLevel)
                            body.add(uih::label(std::format("Level {}: choose a specialization", cdb.progression().specLevel), "small"));
                    }
                    if (ch.flags & net::kCharDevCommands)
                    {
                        body.add(uih::label("Dev", "heading"));
                        auto row = uih::row(6);
                        row->add(uih::button("+1 level", [this, l = ch.level]
                        { sendAction(net::ActionKind::SetLevel, {l + 1}); }));
                        row->add(uih::button("Level 10", [this]
                        { sendAction(net::ActionKind::SetLevel, {10}); }));
                        row->add(uih::button("Level 20", [this]
                        { sendAction(net::ActionKind::SetLevel, {20}); }));
                        row->add(uih::button("Return to spawn", [this]
                        { sendAction(net::ActionKind::ReturnToSpawn); }));
                        row->add(uih::button("Reset class", [this]
                        {
                                sendAction(net::ActionKind::ResetClass);
                                m_game.classPickerDismissed = false; }));
                        body.add(std::move(row));
                        body.add(uih::label("Spawn in front of you:", "small"));
                        auto spawns = uih::column(4);
                        std::unique_ptr<ui::Node> line;
                        int n = 0;
                        for (const auto& c : cdb.creatures())
                        {
                            if (n++ % 5 == 0)
                            {
                                if (line) spawns->add(std::move(line));
                                line = uih::row(4);
                            }
                            auto b = uih::button(c.name, [this, id = c.id]
                            { sendAction(net::ActionKind::SpawnCreature, {}, {id}); }, "tab");
                            line->add(std::move(b));
                        }
                        if (line) spawns->add(std::move(line));
                        body.add(std::move(spawns));
                    }
                }
            }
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

} // namespace bq::client
