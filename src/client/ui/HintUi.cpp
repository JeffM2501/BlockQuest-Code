// ClientApp, Stage 17 milestone 6: the hint panel (docs/HINTS.md, assets:/ui/screens/hint.json). The
// data and the rules are shared code (bq/game/Hints.h); here are what the client notices (dying, a
// full bag, little health), the panel, and the file of hints seen (one for every character).
#include "ClientApp.h"

#include "bq/core/Log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>

namespace bq::client
{

namespace
{

constexpr float kLowHealth = 1.0f / 3.0f;

std::filesystem::path hintsFile(const std::filesystem::path& cacheRoot) { return cacheRoot / "client" / "hints.json"; }

} // namespace

void ClientApp::loadHints()
{
    std::set<std::string> seen;
    if (std::ifstream f(hintsFile(m_assets.paths.cacheRoot)); f)
    {
        const auto j = nlohmann::json::parse(f, nullptr, false);
        if (j.is_object() && j.contains("seen") && j["seen"].is_array())
            for (const auto& id : j["seen"])
                if (id.is_string()) seen.insert(id.get<std::string>());
    }
    m_hints.setSeen(std::move(seen));
}

void ClientApp::saveHints()
{
    // Like the windows' places: benchmarks, screenshots and runs with their own --settings write nothing.
    if (!m_uiReady || m_settingsFile.empty() || m_cli.has("settings")) return;
    const auto path = hintsFile(m_assets.paths.cacheRoot);
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream f(path);
    f << nlohmann::json{{"seen", m_hints.seen()}}.dump(2);
    if (!f) BQ_LOG_WARN("ui", "can't write {}", path.string());
}

void ClientApp::bindHintUi()
{
    if (ui::Node* r = m_ui.screen("hint"))
        if (ui::Node* b = r->find("hint.ok")) b->onClick = [this]
        { m_hints.dismiss(); };
}

void ClientApp::updateHintUi(double t)
{
    const HintDef* h = nullptr;
    const auto& g = m_game;
    if (!m_hintShot.empty()) h = m_content.hints.find(m_hintShot);
    else if (g.haveSelf && g.haveInventory && g.questsAt > 0.0)
    {
        const auto& s = g.self;
        const bool dead = (s.state & net::kStateDead) != 0;
        if (dead && !m_hintsWasDead) m_hints.happened(HintOn::Died);
        m_hintsWasDead = dead;
        if (!dead && s.maxHealth > 0 && static_cast<float>(s.health) < static_cast<float>(s.maxHealth) * kLowHealth) m_hints.happened(HintOn::LowHealth);
        bool full = true;
        for (int i = 0; i < kInventorySlots && full; ++i) full = !std::holds_alternative<std::monostate>(g.inv.at(i));
        if (full && !m_hintsWasFull) m_hints.happened(HintOn::BagFull);
        m_hintsWasFull = full;
        h = m_hints.update(t, g.quests, m_content.quests, &g.inv);
        if (m_hints.changed()) saveHints();
        if (!m_settings.on(Opt::Hints)) h = nullptr;
    }
    m_ui.show("hint", h != nullptr);
    if (!h) return;
    if (ui::Node* r = m_ui.screen("hint"))
    {
        if (ui::Node* n = r->find("hint")) n->visible = true;
        if (ui::Node* n = r->find("hint.text")) n->text = keyText(h->text);
    }
}

} // namespace bq::client
