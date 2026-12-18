#include "TradeTools.h"

#include "bq/core/CommandLine.h"
#include "bq/items/NpcMarket.h"

#include <imgui.h>

#include <algorithm>
#include <format>

namespace bq::editor
{

namespace
{

u64 fieldKey(size_t i, std::string_view field) { return (static_cast<u64>(i + 1) << 32) ^ std::hash<std::string_view>{}(field); }

std::string str(const edit::TradeJson& o, const char* k) { return o.is_object() && o.contains(k) && o[k].is_string() ? o[k].get<std::string>() : std::string(); }

double num(const edit::TradeJson& o, const char* k, double fallback) { return o.is_object() && o.contains(k) && o[k].is_number() ? o[k].get<double>() : fallback; }

void problemsPanel(const char* window, const std::vector<std::string>& problems)
{
    if (ImGui::Begin(window))
    {
        if (problems.empty()) ImGui::TextColored(ImVec4(0.5f, 0.9f, 0.5f, 1.0f), "The game loads this file.");
        for (const auto& p : problems) ImGui::TextWrapped("%s", p.c_str());
    }
    ImGui::End();
}

std::string vfsNameOf(const std::filesystem::path& file, const std::filesystem::path& assetsRoot)
{
    if (file.empty()) return {};
    std::error_code ec;
    const std::string rel = std::filesystem::relative(file, assetsRoot, ec).generic_string();
    return ec || rel.empty() || rel.starts_with("..") ? std::string() : "assets:/" + rel;
}

template <class Tool>
std::string saveChecked(Tool& tool, const std::filesystem::path& file)
{
    if (const auto& p = tool.problems(); !p.empty()) return "not saved, the game would refuse it: " + p.front();
    if (auto err = writeFileAtomic(file, tool.doc.save()); !err.empty()) return err;
    tool.doc.markSaved();
    return {};
}

} // namespace

// ---- Market ------------------------------------------------------------------------------------

MarketTool::MarketTool(const GameContent& c) : content(&c) { doc.newFile(); }

void MarketTool::newDocument()
{
    doc.newFile();
    path.clear();
    selected = -1;
    m_revSeen = ~0ull;
}

std::string MarketTool::openFile(const std::filesystem::path& file)
{
    std::vector<u8> bytes;
    if (!readFileBytes(file, bytes)) return "can't read " + file.string();
    std::string err;
    if (!doc.load(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), &err)) return err;
    path = file;
    selected = doc.size() ? 0 : -1;
    m_revSeen = ~0ull;
    return {};
}

std::string MarketTool::saveFile(const std::filesystem::path& file) { return saveChecked(*this, file); }

const std::vector<std::string>& MarketTool::problems()
{
    if (m_revSeen != doc.revision())
    {
        m_revSeen = doc.revision();
        m_problems = doc.problems(content->items);
    }
    return m_problems;
}

std::vector<std::string> MarketTool::itemOptions() const
{
    std::vector<std::string> out;
    for (const auto& it : content->items.items())
        if (it.value > 0 || content->items.valueOf(it.id) > 0) out.push_back(it.id);
    for (const auto& p : content->items.parts()) out.push_back(p.id);
    std::sort(out.begin(), out.end());
    return out;
}

void MarketTool::drawPanels(EditorContext& ctx)
{
    const ItemDatabase& db = content->items;
    const auto& n = content->config.market.npc;
    if (selected >= static_cast<int>(doc.size())) selected = static_cast<int>(doc.size()) - 1;
    if (ImGui::Begin("Basket"))
    {
        ImGui::TextWrapped("What the Merchant Guild posts at Brokers and buys from players (docs/SOCIAL.md#the-npc-market). "
                           "It posts at %.2fx to %.2fx the reference price and buys at or below %.2fx (game.json market.npc).",
            n.sellMin, n.sellMax, n.buyMax);
        if (ImGui::BeginTable("##basket", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY, ImVec2(0.0f, -ImGui::GetFrameHeightWithSpacing() * 2.5f)))
        {
            ImGui::TableSetupColumn("Item", ImGuiTableColumnFlags_WidthStretch, 3.0f);
            ImGui::TableSetupColumn("Lot", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableSetupColumn("A day", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableSetupColumn("Starts at", ImGuiTableColumnFlags_WidthStretch, 1.2f);
            ImGui::TableSetupColumn("A lot posts for", ImGuiTableColumnFlags_WidthStretch, 1.6f);
            ImGui::TableHeadersRow();
            for (size_t i = 0; i < doc.size(); ++i)
            {
                const auto& e = doc.entry(i);
                const std::string item = str(e, "item"), variant = str(e, "variant");
                const u32 value = db.valueOf(item, variant);
                const double ref = referencePrice(value, {}, n.refStart, n.refMin, n.refMax, static_cast<size_t>(n.refSales));
                const double lot = num(e, "lot", 1.0);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                const std::string label = std::format("{}##b{}", db.displayName(item, variant).empty() ? edit::BasketDocument::keyOf(e) : db.displayName(item, variant), i);
                if (ImGui::Selectable(label.c_str(), selected == static_cast<int>(i), ImGuiSelectableFlags_SpanAllColumns)) selected = static_cast<int>(i);
                ImGui::TableNextColumn();
                ImGui::Text("%.0f", lot);
                ImGui::TableNextColumn();
                ImGui::Text("%.0f", num(e, "daily_volume", 0.0));
                ImGui::TableNextColumn();
                ImGui::Text("%u", value);
                ImGui::TableNextColumn();
                ImGui::Text("%.1f", ref);
                ImGui::TableNextColumn();
                ImGui::Text("%.0f-%.0f", ref * lot * n.sellMin, ref * lot * n.sellMax);
            }
            ImGui::EndTable();
        }
        const auto options = itemOptions();
        ImGui::SetNextItemWidth(180.0f);
        if (ImGui::BeginCombo("##newitem", m_newItem.empty() ? "(item)" : m_newItem.c_str(), ImGuiComboFlags_HeightLarge))
        {
            for (const auto& o : options)
                if (ImGui::Selectable(o.c_str(), o == m_newItem)) m_newItem = o;
            ImGui::EndCombo();
        }
        if (db.part(m_newItem))
        {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(140.0f);
            if (ImGui::BeginCombo("##newvariant", m_newVariant.empty() ? "(material)" : m_newVariant.c_str()))
            {
                for (const auto& m : db.materials())
                    if (ImGui::Selectable(m.id.c_str(), m.id == m_newVariant)) m_newVariant = m.id;
                ImGui::EndCombo();
            }
        }
        else m_newVariant.clear();
        ImGui::SameLine();
        if (ImGui::Button("+ Add") && !m_newItem.empty())
        {
            const bool part = db.part(m_newItem) != nullptr;
            if (part && m_newVariant.empty()) ctx.status("Pick the part's material");
            else if (doc.add(m_newItem, m_newVariant, part ? 1 : 10, part ? 6 : 100)) selected = static_cast<int>(doc.size()) - 1;
            else ctx.status(m_newItem + " is in the basket already");
        }
        ImGui::SameLine();
        if (ImGui::Button("Remove") && selected >= 0)
        {
            ctx.status("Removed " + edit::BasketDocument::keyOf(doc.entry(static_cast<size_t>(selected))) + " (Ctrl+Z to undo)");
            doc.remove(static_cast<size_t>(selected));
        }
        ImGui::SameLine();
        if (ImGui::ArrowButton("##up", ImGuiDir_Up) && selected > 0 && doc.move(static_cast<size_t>(selected), -1)) --selected;
        ImGui::SameLine();
        if (ImGui::ArrowButton("##down", ImGuiDir_Down) && selected >= 0 && doc.move(static_cast<size_t>(selected), 1)) ++selected;
    }
    ImGui::End();

    if (ImGui::Begin("Basket entry") && selected >= 0)
    {
        const size_t i = static_cast<size_t>(selected);
        const auto& e = doc.entry(i);
        ImGui::Text("%s", edit::BasketDocument::keyOf(e).c_str());
        int lot = static_cast<int>(num(e, "lot", 1.0)), volume = static_cast<int>(num(e, "daily_volume", 0.0));
        if (ImGui::InputInt("Lot", &lot)) doc.set(i, "lot", std::clamp(lot, 1, 1000), fieldKey(i, "lot"));
        ImGui::SetItemTooltip("How many it posts at once (1..1000)");
        if (ImGui::InputInt("Daily volume", &volume)) doc.set(i, "daily_volume", std::clamp(volume, 1, 100000), fieldKey(i, "daily_volume"));
        ImGui::SetItemTooltip("The most it posts, and the most it buys, in a server day (at least the lot)");
    }
    ImGui::End();
    problemsPanel("Market problems", problems());
}

// ---- Vendors -----------------------------------------------------------------------------------

VendorTool::VendorTool(const GameContent& c, vfs::AssetSystem& assets) : content(&c), m_assets(&assets) { newDocument(); }

void VendorTool::newDocument()
{
    doc.load(R"({ "vendors": [] })", nullptr);
    path.clear();
    m_openedFrom.clear();
    selected.clear();
    m_revSeen = ~0ull;
}

std::string VendorTool::openFile(const std::filesystem::path& file)
{
    std::vector<u8> bytes;
    if (!readFileBytes(file, bytes)) return "can't read " + file.string();
    std::string err;
    if (!doc.load(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), &err)) return err;
    path = file;
    m_openedFrom = vfsNameOf(file, m_assets->paths.assetsRoot);
    const auto ids = doc.vendorIds();
    selected = ids.empty() ? std::string() : ids.front();
    m_revSeen = ~0ull;
    return {};
}

std::string VendorTool::saveFile(const std::filesystem::path& file) { return saveChecked(*this, file); }

void VendorTool::applyOptions(const CommandLine& cli)
{
    if (auto v = cli.get("vendor"); v && doc.vendor(*v)) selected = *v;
}

std::string VendorTool::selfName() const
{
    const std::string s = vfsNameOf(path, m_assets->paths.assetsRoot);
    return s.empty() ? m_openedFrom : s;
}

const std::vector<std::string>& VendorTool::problems()
{
    if (m_revSeen != doc.revision())
    {
        m_revSeen = doc.revision();
        m_problems = doc.problems(m_assets->vfs, selfName(), &content->blockRegistry, content->combat);
    }
    return m_problems;
}

void VendorTool::drawPanels(EditorContext&)
{
    if (!selected.empty() && !doc.vendor(selected)) selected.clear();
    if (ImGui::Begin("Vendor list"))
    {
        for (const auto& id : doc.vendorIds())
        {
            const auto* v = doc.vendor(id);
            std::string flags;
            for (const char* f : {"bank", "broker", "bazaar", "stall", "consign", "repairs"})
                if (v->value(f, false)) flags += std::string(flags.empty() ? "" : ", ") + f;
            if (ImGui::Selectable(std::format("{}##{}", str(*v, "name").empty() ? id : str(*v, "name"), id).c_str(), id == selected)) selected = id;
            ImGui::SameLine();
            ImGui::TextDisabled("%s", flags.empty() ? id.c_str() : (id + " (" + flags + ")").c_str());
        }
    }
    ImGui::End();

    if (ImGui::Begin("Trade terms") && !selected.empty())
    {
        const auto& v = *doc.vendor(selected);
        const u64 k = std::hash<std::string>{}(selected);
        ImGui::Text("%s (%s), creature %s", str(v, "name").c_str(), selected.c_str(), str(v, "creature").c_str());
        if (v.value("bank", false) || v.value("broker", false) || v.value("bazaar", false) || v.value("stall", false) || v.value("consign", false))
            ImGui::TextWrapped("This vendor is a service (bank, Broker, Bazaar, stall or Consigner): it doesn't buy or prefer anything.");
        else
        {
            float sellRate = static_cast<float>(num(v, "sell_rate", 0.25)), markup = static_cast<float>(num(v, "markup", 1.5));
            if (ImGui::SliderFloat("Sell rate", &sellRate, 0.0f, 1.0f, "%.2f")) doc.set(selected, "sell_rate", std::round(sellRate * 100.0) / 100.0, k ^ 1);
            ImGui::SetItemTooltip("What it pays for what it buys, x the item's value");
            if (ImGui::SliderFloat("Markup", &markup, 1.0f, 4.0f, "%.2f")) doc.set(selected, "markup", std::round(markup * 100.0) / 100.0, k ^ 2);
            ImGui::SetItemTooltip("What it charges, x the item's value");
            ImGui::SeparatorText("Prefers");
            ImGui::TextWrapped("Kinds it pays the prefer rate for, even outside what it buys (docs/SOCIAL.md#merchants). At most 16.");
            std::vector<std::string> prefers;
            if (v.contains("prefers") && v["prefers"].is_array())
                for (const auto& p : v["prefers"])
                    if (p.is_string()) prefers.push_back(p.get<std::string>());
            const auto kinds = edit::tradeKindOptions(content->items);
            if (ImGui::BeginChild("##kinds", ImVec2(0.0f, ImGui::GetTextLineHeightWithSpacing() * 7.0f), ImGuiChildFlags_Borders))
            {
                for (const auto& kind : kinds)
                {
                    bool on = std::find(prefers.begin(), prefers.end(), kind) != prefers.end();
                    if (ImGui::Checkbox(kind.c_str(), &on))
                    {
                        auto next = prefers;
                        if (on) next.push_back(kind);
                        else next.erase(std::remove(next.begin(), next.end(), kind), next.end());
                        doc.set(selected, "prefers", next.empty() ? edit::TradeJson() : edit::TradeJson(next));
                        if (next.empty()) doc.set(selected, "prefer_rate", edit::TradeJson());
                    }
                }
            }
            ImGui::EndChild();
            if (!prefers.empty())
            {
                float rate = static_cast<float>(num(v, "prefer_rate", sellRate));
                if (ImGui::SliderFloat("Prefer rate", &rate, 0.0f, 1.0f, "%.2f")) doc.set(selected, "prefer_rate", std::round(rate * 100.0) / 100.0, k ^ 3);
                ImGui::SetItemTooltip("What it pays for those kinds, x the item's value (default: the sell rate)");
            }
        }
    }
    ImGui::End();
    problemsPanel("Vendor problems", problems());
}

} // namespace bq::editor
