// The Caravan Master's travel window (Stage 10; docs/WORLD_MAP_AND_TRAVEL.md#caravans): the towns
// this character has visited, nearest first, with the distance and the fare; Go pays and travels.
// The server sends the list (CaravanState) when the window opens and closes it when you walk away.
#include "ClientApp.h"

#include "ui/UiHelpers.h"

#include <format>

namespace bq::client
{

void ClientApp::bindTravelUi()
{
    ui::Node* r = m_ui.screen("travel");
    if (!r) return;
    if (ui::Node* b = r->find("travel.close")) b->onClick = [this]
    {
        if (m_game.caravan) sendAction(net::ActionKind::CaravanClose, {});
        m_game.caravan.reset();
    };
    if (ui::Node* n = r->find("travel.list")) n->userText.clear();
}

void ClientApp::updateTravelUi()
{
    const auto& g = m_game;
    m_ui.show("travel", g.caravan.has_value());
    ui::Node* r = m_ui.screen("travel");
    if (!r || !g.caravan) return;
    const net::CaravanState& c = *g.caravan;
    const u64 gold = g.character ? g.character->gold : 0;
    if (ui::Node* n = r->find("travel.title")) n->text = c.from.empty() ? std::string("Caravans") : "Caravans from " + c.from;
    if (ui::Node* n = r->find("travel.gold")) n->text = std::format("{} gold", gold);
    if (ui::Node* n = r->find("travel.hint"))
        n->text = c.destinations.empty() ? "No other town you've visited yet. Explore, and come back." : "Towns you have visited. The fare goes by the distance.";
    ui::Node* list = r->find("travel.list");
    if (!list) return;
    std::string key = std::format("{}|{}|{}", c.master, c.from, gold);
    for (const auto& d : c.destinations) key += std::format("|{},{},{}", d.town.regionX, d.town.regionZ, d.fee);
    if (!uih::changed(*list, key)) return;
    for (const auto& d : c.destinations)
    {
        auto row = uih::row(8);
        auto name = uih::label(d.name, "bold");
        name->size.x = 190;
        row->add(std::move(name));
        auto dist = uih::label(d.metres >= 1000 ? std::format("{:.1f} km", d.metres / 1000.0) : std::format("{} m", d.metres), "small");
        dist->size.x = 70;
        dist->textAlign = ui::Align::End;
        row->add(std::move(dist));
        auto fee = uih::label(std::format("{} gold", d.fee), "bold", gold >= d.fee ? 0xF2D27AFFu : 0xE06050FFu);
        fee->size.x = 80;
        fee->textAlign = ui::Align::End;
        row->add(std::move(fee));
        const i32 rx = d.town.regionX, rz = d.town.regionZ;
        auto go = uih::button("Go", [this, rx, rz]
        { sendAction(net::ActionKind::CaravanTravel, {rx, rz}); });
        go->size.x = 60;
        go->enabled = gold >= d.fee;
        if (!go->enabled) go->tooltip = "Not enough gold";
        row->add(std::move(go));
        list->add(std::move(row));
    }
}

} // namespace bq::client
