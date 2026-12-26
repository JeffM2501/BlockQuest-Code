// The settings window (Stage 17 milestone 2, docs/SETTINGS.md): assets/ui/screens/settings.json is
// its frame; the rows come from the options table, a slider, a pair of arrows or a checkbox each.
// It opens over the game and over the start screens alike.
#include "../ClientApp.h"

#include "UiHelpers.h"

#include <format>

namespace bq::client
{

namespace
{

constexpr float kTextWidth = 330.0f, kControlWidth = 250.0f, kValueWidth = 78.0f;

} // namespace

void ClientApp::openSettings(const std::string& tab)
{
    if (!tab.empty()) m_uiCache.settingsTab = tab;
    m_showSettings = true;
    setMouseLook(false);
}

void ClientApp::closeSettings()
{
    m_showSettings = false;
    m_keyCapture.reset();
    m_keyNote.clear();
    saveSettings();
}

void ClientApp::bindSettingsUi()
{
    ui::Node* r = m_ui.screen("settings");
    if (!r) return;
    for (const char* id : {"settings.close", "settings.done"})
        if (ui::Node* b = r->find(id)) b->onClick = [this]
        { closeSettings(); };
    if (ui::Node* b = r->find("settings.reset")) b->onClick = [this]
    {
        for (const auto& d : optionTable())
            if (d.tab == m_uiCache.settingsTab) setOption(d.opt, d.def);
        m_keyCapture.reset();
        m_keyNote.clear();
        if (m_uiCache.settingsTab == "keys") setKeys(KeyBinds());
    };
    if (ui::Node* n = r->find("settings.tabs")) n->userText.clear();
    if (ui::Node* n = r->find("settings.body")) n->userText.clear();
}

void ClientApp::updateSettingsUi()
{
    m_ui.show("settings", m_showSettings);
    ui::Node* r = m_showSettings ? m_ui.screen("settings") : nullptr;
    if (!r) return;
    const std::string& tab = m_uiCache.settingsTab;
    if (ui::Node* tabs = r->find("settings.tabs"); tabs && uih::changed(*tabs, tab))
        for (const auto& t : settingsTabs())
            tabs->add(uih::button(std::string(t.label), [this, id = std::string(t.id)]
            {
                m_uiCache.settingsTab = id;
                m_keyCapture.reset();
                m_keyNote.clear();
            }, t.id == tab ? "tab_active" : "tab"));
    ui::Node* body = r->find("settings.body");
    if (!body) return;
    if (ui::Node* n = r->find("settings.note"))
    {
        n->visible = tab == "keys";
        n->text = m_keyNote.empty() ? "Click a key, then press the new one: a key, a mouse button, or one with Shift, Ctrl or Alt. Esc leaves it as it was; a right click takes it away." : m_keyNote;
    }
    if (tab == "keys") return updateKeysTab(*body);

    // Rows are made once a tab and then kept: replacing a slider would drop it mid-drag.
    if (uih::changed(*body, tab + std::to_string(m_keysVersion))) // two of the texts name a key
    {
        body->scrollY = 0.0f;
        for (const auto& d : optionTable())
        {
            if (d.tab != tab) continue;
            const Opt o = d.opt;
            const std::string id = "opt." + std::string(d.key);
            auto row = uih::row(12);
            auto text = uih::column(0);
            text->size.x = kTextWidth;
            text->add(uih::label(std::string(d.label)));
            text->add(uih::wrapped(keyText(d.help), kTextWidth, "small"))->color = 0xA89F8EFF;
            row->add(std::move(text));

            auto control = uih::row(6);
            control->size.x = kControlWidth;
            if (d.kind == OptKind::Range)
            {
                auto s = uih::node(ui::NodeType::Slider);
                s->id = id;
                s->size = {kControlWidth - kValueWidth - 6.0f, 22.0f};
                s->onSlide = [this, &d](float v)
                { setOption(d.opt, d.min + v * (d.max - d.min)); };
                control->add(std::move(s));
                auto value = uih::label("");
                value->id = id + ".value";
                value->size.x = kValueWidth;
                value->textAlign = ui::Align::End;
                control->add(std::move(value));
            }
            else if (d.kind == OptKind::Choice)
            {
                auto step = [this, o, count = static_cast<int>(d.choices.size())](int by)
                { setOption(o, static_cast<float>((m_settings.index(o) + by + count) % count)); };
                auto less = uih::button("<", [step]
                { step(-1); });
                less->size.x = 34.0f;
                control->add(std::move(less));
                auto value = uih::label("");
                value->id = id + ".value";
                value->size.x = kControlWidth - 2.0f * (34.0f + 6.0f);
                value->textAlign = ui::Align::Center;
                control->add(std::move(value));
                auto more = uih::button(">", [step]
                { step(1); });
                more->size.x = 34.0f;
                control->add(std::move(more));
            }
            else
            {
                auto c = uih::node(ui::NodeType::Checkbox);
                c->id = id;
                c->onChange = [this, o](const std::string& v)
                { setOption(o, v == "1" ? 1.0f : 0.0f); };
                control->add(std::move(c));
            }
            row->add(std::move(control));
            body->add(std::move(row));
        }
    }

    // What is in force now: other keys change some of these too (V, F1, the wheel, the loot window).
    for (const auto& d : optionTable())
    {
        if (d.tab != tab) continue;
        const std::string id = "opt." + std::string(d.key);
        if (ui::Node* n = body->find(id))
        {
            if (d.kind == OptKind::Range) n->value = std::clamp((m_settings.get(d.opt) - d.min) / (d.max - d.min), 0.0f, 1.0f);
            else n->checked = m_settings.on(d.opt);
            if (d.kind == OptKind::Toggle) n->text = m_settings.text(d.opt);
        }
        if (ui::Node* n = body->find(id + ".value"))
            n->text = d.opt == Opt::UiScale && m_uiScaleFlag > 0.0f ? std::format("{:.0f}%", m_uiScaleFlag * 100.0f) : m_settings.text(d.opt);
    }
}

// Every action with its key and a second one. A click on either waits for the new key
// (ClientApp::captureKeyEvent).
void ClientApp::updateKeysTab(ui::Node& body)
{
    constexpr float kLabelWidth = 270.0f, kKeyWidth = 152.0f;
    if (uih::changed(body, "keys"))
    {
        body.scrollY = 0.0f;
        std::string_view group;
        for (const auto& d : keyActionTable())
        {
            if (d.group != group) body.add(uih::label(std::string(group = d.group), "heading"));
            auto row = uih::row(6);
            row->add(uih::wrapped(std::string(d.label), kLabelWidth));
            for (int slot = 0; slot < KeyBinds::kSlots; ++slot)
            {
                auto b = uih::button("", [this, a = d.action, slot]
                {
                    m_keyCapture = KeyCapture{a, slot, 0};
                    m_keyNote.clear();
                });
                b->id = std::format("key.{}.{}", d.id, slot);
                b->size.x = kKeyWidth;
                b->tooltip = slot == 0 ? "Click to change it, right click to take it away" : "A second key for the same thing";
                b->onRightClick = [this, a = d.action, slot]
                {
                    m_keyCapture.reset();
                    m_keyNote.clear();
                    KeyBinds keys = m_settings.keys();
                    keys.clear(a, slot);
                    setKeys(keys);
                };
                row->add(std::move(b));
            }
            body.add(std::move(row));
        }
    }
    for (const auto& d : keyActionTable())
        for (int slot = 0; slot < KeyBinds::kSlots; ++slot)
            if (ui::Node* b = body.find(std::format("key.{}.{}", d.id, slot)))
            {
                const bool waiting = m_keyCapture && m_keyCapture->action == d.action && m_keyCapture->slot == slot;
                b->text = waiting ? "Press a key..." : keyLabel(m_settings.keys().get(d.action, slot));
                if (b->text.empty() && slot == 0 && !m_settings.keys().first(d.action)) b->text = "no key";
            }
}

} // namespace bq::client
