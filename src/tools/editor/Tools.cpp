#include "Tools.h"

#include "EditorDraw.h"

#include "bq/world/BlockRegistry.h"

#include <glm/ext/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/matrix.hpp>
#include <imgui.h>

#include <format>
#include <fstream>
#include <system_error>

namespace bq::editor
{

// ---- files -------------------------------------------------------------------------------------

std::string writeFileAtomic(const std::filesystem::path& file, std::span<const u8> bytes)
{
    std::error_code ec;
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
    const auto tmp = std::filesystem::path(file).concat(".tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return "can't write " + tmp.string();
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!out) return "write failed: " + tmp.string();
    }
    std::filesystem::rename(tmp, file, ec);
    if (ec) return "can't replace " + file.string() + ": " + ec.message();
    return {};
}

std::string writeFileAtomic(const std::filesystem::path& file, std::string_view text)
{
    return writeFileAtomic(file, std::span<const u8>(reinterpret_cast<const u8*>(text.data()), text.size()));
}

bool readFileBytes(const std::filesystem::path& file, std::vector<u8>& out)
{
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

// ---- Animation ---------------------------------------------------------------------------------

std::filesystem::path AnimTool::suggestedPath(const vfs::WorkspacePaths& p) const { return folder(p) / "untitled" / (doc.state().name + ".bqanim"); }

std::string AnimTool::openFile(const std::filesystem::path& file)
{
    std::vector<u8> bytes;
    if (!readFileBytes(file, bytes)) return "can't read " + file.string();
    if (auto err = doc.open(bytes); !err.empty()) return err;
    path = file;
    time = 0.0f;
    return {};
}

std::string AnimTool::saveFile(const std::filesystem::path& file)
{
    if (auto err = model::validate(doc.state()); !err.empty()) return err;
    if (auto err = writeFileAtomic(file, doc.save()); !err.empty()) return err;
    doc.markSaved();
    path = file;
    return {};
}

void AnimTool::drawPanels(EditorContext&)
{
    const auto& c = doc.state();
    if (ImGui::Begin("Properties"))
    {
        ImGui::SeparatorText(c.name.c_str());
        ImGui::Text("length %.2f s%s, %zu tracks, %zu events", c.length, c.loop ? " (loops)" : "", c.tracks.size(), c.events.size());
        ImGui::SliderFloat("time", &time, 0.0f, c.length, "%.2f s");
        ImGui::TextDisabled("The timeline arrives with the Animation Editor (milestone 6).");
    }
    ImGui::End();
    if (ImGui::Begin("Outliner"))
    {
        ImGui::SeparatorText("Tracks");
        for (const auto& t : c.tracks) ImGui::BulletText("%s  %s  (%zu keys)", t.node.c_str(), std::string(model::channelName(t.channel)).c_str(), t.keys.size());
        ImGui::SeparatorText("Events");
        for (const auto& e : c.events) ImGui::BulletText("%.2f  %s  %s", e.time, e.name.c_str(), e.tag.c_str());
    }
    ImGui::End();
}

} // namespace bq::editor
