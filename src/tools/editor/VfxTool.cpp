#include "VfxTool.h"

#include "EditorDraw.h"

#include "bq/vfx/ParticleAtlas.h"
#include "gpu/Renderer.h"

#include <glm/gtc/constants.hpp>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <format>

namespace bq::editor
{

namespace
{

using edit::VfxField;
using edit::VfxJson;

constexpr const char* kShapes[] = {"point", "sphere", "box", "ring", "cone", "disc"};
constexpr const char* kBlends[] = {"add", "alpha", "emit"};
constexpr const char* kAligns[] = {"camera", "velocity"};

std::string lower(std::string s)
{
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// "#RRGGBB" <-> sRGB floats (what ColorEdit shows).
bool hexToRgb(const std::string& s, float out[3])
{
    if (s.size() != 7 || s[0] != '#') return false;
    unsigned v = 0;
    if (std::sscanf(s.c_str() + 1, "%6x", &v) != 1) return false;
    out[0] = static_cast<float>((v >> 16) & 0xFF) / 255.0f;
    out[1] = static_cast<float>((v >> 8) & 0xFF) / 255.0f;
    out[2] = static_cast<float>(v & 0xFF) / 255.0f;
    return true;
}

std::string rgbToHex(const float c[3])
{
    auto b = [](float f)
    { return static_cast<int>(std::lround(std::clamp(f, 0.0f, 1.0f) * 255.0f)); };
    return std::format("#{:02X}{:02X}{:02X}", b(c[0]), b(c[1]), b(c[2]));
}

float num(const VfxJson& j, float fallback = 0.0f) { return j.is_number() ? j.get<float>() : fallback; }

// Rounds away float noise so files stay readable (0.30000001 -> 0.3).
VfxJson tidy(float f)
{
    const double r = std::round(static_cast<double>(f) * 10000.0) / 10000.0;
    if (r == std::floor(r) && std::abs(r) < 1e9) return static_cast<long long>(r);
    return r;
}

VfxJson vec3Json(const float v[3]) { return VfxJson::array({tidy(v[0]), tidy(v[1]), tidy(v[2])}); }

int indexOf(const char* const* names, int count, const std::string& s, int fallback)
{
    for (int i = 0; i < count; ++i)
        if (s == names[i]) return i;
    return fallback;
}

// A value edited by one widget: the new value when it changed this frame. Drags merge into one
// undo step until the widget lets go.
struct FieldEdit
{
    std::optional<VfxJson> value;
    u64 merge = 0;
};

void endMerge(edit::VfxDocument& doc)
{
    if (ImGui::IsItemDeactivated()) doc.breakMerge();
}

// Curve keys [[t, v], ...] or a plain number; a little plot under the keys.
FieldEdit curveEditor(edit::VfxDocument& doc, const VfxJson& v)
{
    FieldEdit out;
    if (!v.is_array())
    {
        float f = num(v, 1.0f);
        if (ImGui::DragFloat("##v", &f, 0.01f)) out = {tidy(f), ImGui::GetItemID()};
        endMerge(doc);
        ImGui::SameLine();
        if (ImGui::SmallButton("keys")) out = {VfxJson::array({VfxJson::array({0, tidy(f)}), VfxJson::array({1, tidy(f)})}), 0};
        return out;
    }
    VfxJson keys = v;
    int remove = -1;
    for (size_t i = 0; i < keys.size(); ++i)
    {
        if (!keys[i].is_array() || keys[i].size() != 2) continue;
        ImGui::PushID(static_cast<int>(i));
        float kv[2] = {num(keys[i][0]), num(keys[i][1])};
        ImGui::SetNextItemWidth(-30.0f);
        if (ImGui::DragFloat2("##k", kv, 0.01f))
        {
            kv[0] = std::clamp(kv[0], 0.0f, 1.0f);
            keys[i] = VfxJson::array({tidy(kv[0]), tidy(kv[1])});
            out = {keys, ImGui::GetItemID()};
        }
        endMerge(doc);
        ImGui::SameLine();
        if (ImGui::SmallButton("x")) remove = static_cast<int>(i);
        ImGui::PopID();
    }
    if (remove >= 0 && keys.size() > 1)
    {
        keys.erase(keys.begin() + remove);
        out = {keys, 0};
    }
    if (ImGui::SmallButton("+ key"))
    {
        const float last = keys.empty() ? 1.0f : num(keys.back()[1], 1.0f);
        keys.push_back(VfxJson::array({1, tidy(last)}));
        out = {keys, 0};
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("constant") && !keys.empty()) out = {keys[0].is_array() ? keys[0][1] : VfxJson(1), 0};
    // Plot: linear between the keys (keys are sorted by t when the game loads them).
    std::vector<std::pair<float, float>> k;
    for (const auto& e : keys)
        if (e.is_array() && e.size() == 2) k.emplace_back(num(e[0]), num(e[1]));
    std::sort(k.begin(), k.end());
    float samples[48];
    float lo = 0.0f, hi = 0.0f;
    for (int i = 0; i < 48; ++i)
    {
        const float t = static_cast<float>(i) / 47.0f;
        float s = k.empty() ? 0.0f : k.front().second;
        for (size_t j = 1; j < k.size(); ++j)
            if (t >= k[j - 1].first && t <= k[j].first)
            {
                const float span = std::max(1e-5f, k[j].first - k[j - 1].first);
                s = k[j - 1].second + (k[j].second - k[j - 1].second) * (t - k[j - 1].first) / span;
                break;
            }
            else if (t > k[j].first) s = k[j].second;
        samples[i] = s;
        lo = i ? std::min(lo, s) : s;
        hi = i ? std::max(hi, s) : s;
    }
    ImGui::PlotLines("##plot", samples, 48, 0, nullptr, std::min(0.0f, lo), std::max(hi, lo + 1e-3f), ImVec2(-1.0f, 40.0f));
    return out;
}

// A colour: "#RRGGBB" or "tint".
bool colourValue(const char* id, VfxJson& v, u64& merge)
{
    bool changed = false;
    bool isTint = v.is_string() && v.get<std::string>() == "tint";
    if (ImGui::Checkbox(std::format("tint##{}", id).c_str(), &isTint))
    {
        v = isTint ? VfxJson("tint") : VfxJson("#FFFFFF");
        merge = 0;
        changed = true;
    }
    if (!isTint)
    {
        ImGui::SameLine();
        float c[3] = {1, 1, 1};
        if (v.is_string()) hexToRgb(v.get<std::string>(), c);
        if (ImGui::ColorEdit3(id, c, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel))
        {
            v = rgbToHex(c);
            merge = ImGui::GetItemID();
            changed = true;
        }
    }
    return changed;
}

FieldEdit gradientEditor(edit::VfxDocument& doc, const VfxJson& v, const float tint[3])
{
    FieldEdit out;
    if (!v.is_array())
    {
        VfxJson c = v;
        u64 merge = 0;
        if (colourValue("##c", c, merge)) out = {c, merge};
        endMerge(doc);
        ImGui::SameLine();
        if (ImGui::SmallButton("keys")) out = {VfxJson::array({VfxJson::array({0, v}), VfxJson::array({1, v})}), 0};
        return out;
    }
    VfxJson keys = v;
    int remove = -1;
    for (size_t i = 0; i < keys.size(); ++i)
    {
        if (!keys[i].is_array() || keys[i].size() != 2) continue;
        ImGui::PushID(static_cast<int>(i));
        float t = num(keys[i][0]);
        ImGui::SetNextItemWidth(70.0f);
        if (ImGui::DragFloat("##t", &t, 0.01f, 0.0f, 1.0f))
        {
            keys[i][0] = tidy(t);
            out = {keys, ImGui::GetItemID()};
        }
        endMerge(doc);
        ImGui::SameLine();
        VfxJson c = keys[i][1];
        u64 merge = 0;
        if (colourValue("##c", c, merge))
        {
            keys[i][1] = c;
            out = {keys, merge};
        }
        endMerge(doc);
        ImGui::SameLine();
        if (ImGui::SmallButton("x")) remove = static_cast<int>(i);
        ImGui::PopID();
    }
    if (remove >= 0 && keys.size() > 1)
    {
        keys.erase(keys.begin() + remove);
        out = {keys, 0};
    }
    if (ImGui::SmallButton("+ key"))
    {
        keys.push_back(VfxJson::array({1, keys.empty() ? VfxJson("#FFFFFF") : keys.back()[1]}));
        out = {keys, 0};
    }
    // Preview bar (tint keys show the preview tint).
    std::vector<std::pair<float, ImU32>> stops;
    for (const auto& e : keys)
    {
        if (!e.is_array() || e.size() != 2) continue;
        float c[3] = {1, 1, 1};
        if (e[1].is_string() && e[1].get<std::string>() == "tint") std::copy(tint, tint + 3, c);
        else if (e[1].is_string()) hexToRgb(e[1].get<std::string>(), c);
        stops.emplace_back(num(e[0]), ImGui::ColorConvertFloat4ToU32(ImVec4(c[0], c[1], c[2], 1.0f)));
    }
    std::sort(stops.begin(), stops.end(), [](const auto& a, const auto& b)
    { return a.first < b.first; });
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, h = 12.0f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (!stops.empty())
    {
        float x0 = p.x;
        ImU32 c0 = stops.front().second;
        for (const auto& [t, c] : stops)
        {
            const float x1 = p.x + w * std::clamp(t, 0.0f, 1.0f);
            dl->AddRectFilledMultiColor({x0, p.y}, {x1, p.y + h}, c0, c, c, c0);
            x0 = x1;
            c0 = c;
        }
        dl->AddRectFilled({x0, p.y}, {p.x + w, p.y + h}, c0);
    }
    ImGui::Dummy({w, h + 2.0f});
    return out;
}

FieldEdit fieldEditor(edit::VfxDocument& doc, const edit::VfxFieldInfo& f, const VfxJson& v, const std::vector<std::string>& sprites,
    const float tint[3])
{
    FieldEdit out;
    ImGui::SetNextItemWidth(-1.0f);
    switch (f.kind)
    {
        case VfxField::Number:
        {
            float x = num(v);
            if (ImGui::DragFloat("##v", &x, 0.01f)) out = {tidy(x), ImGui::GetItemID()};
            endMerge(doc);
            break;
        }
        case VfxField::Range:
        {
            if (v.is_array() && v.size() == 2)
            {
                float r[2] = {num(v[0]), num(v[1])};
                ImGui::SetNextItemWidth(-60.0f);
                if (ImGui::DragFloat2("##v", r, 0.01f)) out = {VfxJson::array({tidy(r[0]), tidy(r[1])}), ImGui::GetItemID()};
                endMerge(doc);
                ImGui::SameLine();
                if (ImGui::SmallButton("single")) out = {tidy(r[0]), 0};
            }
            else
            {
                float x = num(v);
                ImGui::SetNextItemWidth(-60.0f);
                if (ImGui::DragFloat("##v", &x, 0.01f)) out = {tidy(x), ImGui::GetItemID()};
                endMerge(doc);
                ImGui::SameLine();
                if (ImGui::SmallButton("range")) out = {VfxJson::array({tidy(x), tidy(x)}), 0};
            }
            break;
        }
        case VfxField::Vec3:
        {
            float x[3] = {0, 0, 0};
            if (v.is_array() && v.size() == 3)
                for (int i = 0; i < 3; ++i) x[i] = num(v[static_cast<size_t>(i)]);
            if (ImGui::DragFloat3("##v", x, 0.01f)) out = {vec3Json(x), ImGui::GetItemID()};
            endMerge(doc);
            break;
        }
        case VfxField::Bool:
        {
            bool b = v.is_boolean() && v.get<bool>();
            if (ImGui::Checkbox("##v", &b)) out = {b, 0};
            break;
        }
        case VfxField::Text:
        {
            char buf[256] = {};
            if (v.is_string()) std::snprintf(buf, sizeof(buf), "%s", v.get<std::string>().c_str());
            ImGui::InputText("##v", buf, sizeof(buf));
            if (ImGui::IsItemDeactivatedAfterEdit()) out = {std::string(buf), 0};
            break;
        }
        case VfxField::Shape:
        case VfxField::Blend:
        case VfxField::Align:
        {
            const char* const* names = f.kind == VfxField::Shape ? kShapes : f.kind == VfxField::Blend ? kBlends :
                                                                                                         kAligns;
            const int count = f.kind == VfxField::Shape ? 6 : f.kind == VfxField::Blend ? 3 :
                                                                                          2;
            int i = indexOf(names, count, v.is_string() ? v.get<std::string>() : "", 0);
            if (ImGui::Combo("##v", &i, names, count)) out = {names[i], 0};
            break;
        }
        case VfxField::Sprite:
        {
            const std::string cur = v.is_string() ? v.get<std::string>() : "";
            if (ImGui::BeginCombo("##v", cur.empty() ? "(soft dot)" : cur.c_str()))
            {
                if (ImGui::Selectable("(soft dot)", cur.empty())) out = {VfxJson(), 0};
                for (const auto& s : sprites)
                    if (ImGui::Selectable(s.c_str(), s == cur)) out = {s, 0};
                ImGui::EndCombo();
            }
            break;
        }
        case VfxField::Curve: out = curveEditor(doc, v); break;
        case VfxField::Gradient: out = gradientEditor(doc, v, tint); break;
    }
    return out;
}

// A default value for a property added from the "+ property" menu.
VfxJson defaultFor(const edit::VfxFieldInfo& f)
{
    switch (f.kind)
    {
        case VfxField::Number: return 1;
        case VfxField::Range: return VfxJson::array({0.5, 1});
        case VfxField::Vec3: return VfxJson::array({0, 1, 0});
        case VfxField::Bool: return true;
        case VfxField::Text: return "";
        case VfxField::Shape: return "sphere";
        case VfxField::Blend: return "add";
        case VfxField::Align: return "camera";
        case VfxField::Sprite: return "soft";
        case VfxField::Curve: return VfxJson::array({VfxJson::array({0, 1}), VfxJson::array({1, 0})});
        case VfxField::Gradient: return "#FFFFFF";
    }
    return 1;
}

std::string uniqueId(const edit::VfxDocument& doc, const std::string& base)
{
    if (!doc.effect(base)) return base;
    for (int i = 2;; ++i)
        if (const std::string id = std::format("{}_{}", base, i); !doc.effect(id)) return id;
}

} // namespace

// ---- files ---------------------------------------------------------------------------------------

void VfxTool::newDocument()
{
    doc.newFile();
    doc.addEffect("vfx.new_effect");
    doc.markSaved();
    path.clear();
    m_selected = "vfx.new_effect";
    m_emitter = 0;
    m_revSeen = ~0ull;
}

void VfxTool::nameNew(const std::string& id)
{
    const std::string effect = "vfx." + id;
    if (m_selected.empty() || doc.effect(effect) || !doc.renameEffect(m_selected, effect)) return;
    m_selected = effect;
    m_revSeen = ~0ull;
}

std::string VfxTool::openFile(const std::filesystem::path& file)
{
    std::vector<u8> bytes;
    if (!readFileBytes(file, bytes)) return "can't read " + file.string();
    std::string err;
    if (!doc.load(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), &err)) return err;
    path = file;
    const auto ids = doc.effectIds();
    m_selected = ids.empty() ? std::string() : ids.front();
    m_emitter = doc.emitterCount(m_selected) ? 0 : -1;
    m_revSeen = ~0ull;
    refresh();
    return {};
}

std::string VfxTool::saveFile(const std::filesystem::path& file)
{
    vfx::VfxDefs defs;
    std::vector<std::string> errors;
    if (!doc.validate(defs, errors, file.filename().string())) return errors.empty() ? "the effects don't load" : errors.front();
    if (auto err = writeFileAtomic(file, doc.save()); !err.empty()) return err;
    doc.markSaved();
    path = file;
    return {};
}

void VfxTool::applyOptions(const CommandLine& cli)
{
    if (auto id = cli.get("effect")) selectEffect(*id);
    if (cli.has("move")) moving = alongMotion = true;
    if (auto t = cli.get("time")) simulate(std::stof(*t));
    if (cli.has("pause")) playing = false;
}

bool VfxTool::focusBounds(glm::vec3& lo, glm::vec3& hi) const
{
    const float r = moving ? moveRadius + 1.0f : 1.5f;
    lo = glm::vec3(-r, height - 0.5f, -r);
    hi = glm::vec3(r, height + 3.0f, r);
    return true;
}

// ---- preview -------------------------------------------------------------------------------------

bool VfxTool::selectEffect(const std::string& id)
{
    if (!doc.effect(id)) return false;
    m_selected = id;
    m_emitter = doc.emitterCount(id) ? 0 : -1;
    refresh();
    restart();
    return true;
}

void VfxTool::refresh()
{
    if (doc.revision() == m_revSeen) return;
    m_revSeen = doc.revision();
    auto defs = std::make_shared<vfx::VfxDefs>();
    std::vector<std::string> errors;
    const bool ok = doc.validate(*defs, errors, path.empty() ? "untitled.json" : path.filename().string());
    m_parseErrors = errors;
    if (ok)
    {
        m_defs = std::move(defs);
        m_ps.setDefs(m_defs); // clears the particles
        restart();
    } // else keep previewing the last version that loaded
    checkSprites();
}

void VfxTool::checkSprites()
{
    m_problems = m_parseErrors;
    if (!m_spritesLoaded || !m_defs) return;
    for (const auto& [id, fx] : m_defs->effects)
        for (const auto& em : fx.emitters)
            if (!em.sprite.empty() && std::find(m_spriteNames.begin(), m_spriteNames.end(), em.sprite) == m_spriteNames.end())
                m_problems.push_back(std::format("{}: emitter '{}' uses sprite '{}', which isn't in textures/particles", id, em.name, em.sprite));
}

glm::vec3 VfxTool::emitterPos() const
{
    glm::vec3 p(0.0f, height, 0.0f);
    if (moving) p += glm::vec3(std::cos(m_angle), 0.0f, std::sin(m_angle)) * moveRadius;
    return p;
}

glm::vec3 VfxTool::motionDir() const
{
    if (!alongMotion) return glm::vec3(0.0f, 1.0f, 0.0f);
    return moving ? glm::vec3(-std::sin(m_angle), 0.0f, std::cos(m_angle)) : glm::vec3(1.0f, 0.0f, 0.0f);
}

void VfxTool::restart()
{
    m_ps.clear();
    m_time = m_idle = 0.0f;
    m_handle = 0;
    if (!m_defs || m_selected.empty()) return;
    vfx::SpawnParams p;
    p.pos = emitterPos();
    p.dir = motionDir();
    const float lin[3] = {std::pow(tint[0], 2.2f), std::pow(tint[1], 2.2f), std::pow(tint[2], 2.2f)};
    p.tint = glm::vec3(lin[0], lin[1], lin[2]);
    p.radius = radius;
    p.seed = 1;
    m_handle = m_ps.play(m_selected, p);
}

void VfxTool::advance(float dt, const glm::vec3& camera)
{
    refresh();
    if (!playing) return;
    dt *= timeScale;
    m_time += dt;
    if (moving && moveRadius > 0.01f) m_angle += dt * moveSpeed / moveRadius;
    if (m_handle && m_ps.alive(m_handle)) m_ps.setTransform(m_handle, emitterPos(), motionDir());
    m_ps.update(dt, camera);
    peakParticles = std::max(peakParticles, m_ps.particleCount());
    // One-shots replay after a short pause when looping.
    if (loop && (!m_handle || !m_ps.alive(m_handle)))
    {
        m_idle += dt;
        if (m_idle > 0.6f) restart();
    }
}

void VfxTool::simulate(float seconds, float dt)
{
    refresh();
    const bool was = playing;
    playing = true;
    for (float t = 0.0f; t < seconds; t += dt) advance(dt, glm::vec3(0.0f, 2.0f, 8.0f));
    playing = was;
}

void VfxTool::loadSprites(EditorContext& ctx)
{
    if (m_spritesLoaded || !ctx.assets) return;
    m_spritesLoaded = true;
    std::string err;
    auto atlas = vfx::buildParticleAtlas(ctx.assets->vfs, ctx.renderer ? std::min<i32>(2048, ctx.renderer->maxTextureSize()) : 2048, &err);
    m_spriteNames.clear();
    if (!atlas)
    {
        if (ctx.status) ctx.status("Particle sprites: " + err);
        return;
    }
    for (const auto& [n, _] : atlas->rects) m_spriteNames.push_back(n);
    std::sort(m_spriteNames.begin(), m_spriteNames.end());
    m_ps.setSprites(atlas->rects);
    if (ctx.renderer) ctx.renderer->setParticleAtlas(*atlas);
    checkSprites();
}

void VfxTool::buildScene(EditorContext& ctx, client::FrameView& view)
{
    loadSprites(ctx);
    advance(ImGui::GetIO().DeltaTime, view.cameraPos);
    m_ps.build(m_draw, view.cameraPos);
    view.particles = &m_draw;
    m_lights.clear();
    m_ps.lights(m_lights, view.cameraPos);
    for (const auto& l : m_lights)
    {
        if (view.lights.size() >= client::kMaxPointLights) break;
        client::GpuPointLight g{};
        g.posRadius[0] = l.pos.x;
        g.posRadius[1] = l.pos.y;
        g.posRadius[2] = l.pos.z;
        g.posRadius[3] = l.radius;
        g.colorIntensity[0] = l.color.r;
        g.colorIntensity[1] = l.color.g;
        g.colorIntensity[2] = l.color.b;
        g.colorIntensity[3] = l.intensity;
        view.lights.push_back(g);
    }
}

void VfxTool::drawViewport(EditorContext& ctx)
{
    const glm::vec3 p = emitterPos();
    const ImU32 col = IM_COL32(255, 220, 120, 200);
    wireLine(ctx, p - glm::vec3(0.25f, 0, 0), p + glm::vec3(0.25f, 0, 0), col);
    wireLine(ctx, p - glm::vec3(0, 0, 0.25f), p + glm::vec3(0, 0, 0.25f), col);
    wireLine(ctx, p, p + motionDir() * 0.6f, IM_COL32(120, 220, 255, 220), 2.0f);
    label(ctx, p + glm::vec3(0.0f, 0.3f, 0.0f), col, m_selected.c_str());
    // The ability radius scale_with_radius emitters use, on the ground.
    auto circle = [&](glm::vec3 c, float r, ImU32 cc)
    {
        constexpr int kSeg = 48;
        for (int i = 0; i < kSeg; ++i)
        {
            const float a0 = glm::two_pi<float>() * static_cast<float>(i) / kSeg, a1 = glm::two_pi<float>() * static_cast<float>(i + 1) / kSeg;
            wireLine(ctx, c + glm::vec3(std::cos(a0), 0, std::sin(a0)) * r, c + glm::vec3(std::cos(a1), 0, std::sin(a1)) * r, cc, 1.0f);
        }
    };
    if (radius > 0.0f) circle(glm::vec3(0.0f, height + 0.01f, 0.0f), radius, IM_COL32(255, 140, 60, 110));
    if (moving) circle(glm::vec3(0.0f, height, 0.0f), moveRadius, IM_COL32(120, 220, 255, 70));
}

// ---- panels --------------------------------------------------------------------------------------

void VfxTool::drawPanels(EditorContext& ctx)
{
    if (!m_selected.empty() && !doc.effect(m_selected))
    { // undone away
        const auto ids = doc.effectIds();
        m_selected = ids.empty() ? std::string() : ids.front();
        m_emitter = -1;
    }
    if (m_emitter >= static_cast<int>(doc.emitterCount(m_selected))) m_emitter = static_cast<int>(doc.emitterCount(m_selected)) - 1;
    drawEffectsPanel(ctx);
    drawEffectPanel(ctx);
    drawEmitterPanel(ctx);
    drawPreviewPanel(ctx);
}

void VfxTool::drawEffectsPanel(EditorContext& ctx)
{
    if (ImGui::Begin("Effects"))
    {
        if (ImGui::Button("+ New"))
        {
            const std::string id = uniqueId(doc, "vfx.new_effect");
            if (doc.addEffect(id)) selectEffect(id);
        }
        ImGui::SameLine();
        if (ImGui::Button("Duplicate") && doc.effect(m_selected))
        {
            const std::string id = uniqueId(doc, m_selected + "_copy");
            if (doc.duplicateEffect(m_selected, id)) selectEffect(id);
        }
        ImGui::SameLine();
        if (ImGui::Button("Delete") && doc.effect(m_selected))
        {
            doc.removeEffect(m_selected);
            ctx.status("Deleted " + m_selected + " (Ctrl+Z to undo)");
            m_selected.clear();
        }
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##fxfilter", "filter", m_filter, sizeof(m_filter));
        const std::string f = lower(m_filter);
        ImGui::BeginChild("##fxlist");
        for (const auto& id : doc.effectIds())
        {
            if (!f.empty() && lower(id).find(f) == std::string::npos) continue;
            if (ImGui::Selectable(id.c_str(), id == m_selected)) selectEffect(id);
        }
        ImGui::EndChild();
    }
    ImGui::End();
}

void VfxTool::drawEffectPanel(EditorContext& ctx)
{
    if (ImGui::Begin("Effect"))
    {
        const VfxJson* fx = doc.effect(m_selected);
        if (!fx)
        {
            ImGui::TextDisabled("No effect selected.");
            ImGui::End();
            return;
        }
        // Id (rename on Enter / focus loss).
        if (m_idFor != m_selected || !ImGui::IsAnyItemActive())
        {
            std::snprintf(m_idBuf, sizeof(m_idBuf), "%s", m_selected.c_str());
            m_idFor = m_selected;
        }
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputText("##id", m_idBuf, sizeof(m_idBuf));
        if (ImGui::IsItemDeactivatedAfterEdit() && m_idBuf != m_selected)
        {
            if (doc.renameEffect(m_selected, m_idBuf)) m_selected = m_idBuf;
            else ctx.status(std::format("Can't rename to '{}': taken or empty", m_idBuf));
            fx = doc.effect(m_selected); // renaming rebuilds the effects object
            if (!fx)
            {
                ImGui::End();
                return;
            }
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Names the game plays: ability.<id>.cast|release|projectile|impact|area, status.<id>,\nblock.<name>, "
                              "block.break[.<name>], vfx.<tag>, combat.hit|crit|heal, player.levelup, entity.death");

        float cull = fx->contains("cull_distance") ? num((*fx)["cull_distance"], 60.0f) : 60.0f;
        if (ImGui::DragFloat("Cull distance", &cull, 0.5f, 1.0f, 500.0f, "%.0f m"))
            doc.setEffectValue(m_selected, "cull_distance", tidy(cull), ImGui::GetItemID());
        endMerge(doc);
        char comment[256] = {};
        if (fx->contains("comment") && (*fx)["comment"].is_string()) std::snprintf(comment, sizeof(comment), "%s", (*fx)["comment"].get<std::string>().c_str());
        ImGui::InputText("Comment", comment, sizeof(comment));
        if (ImGui::IsItemDeactivatedAfterEdit()) doc.setEffectValue(m_selected, "comment", comment[0] ? VfxJson(comment) : VfxJson());

        // Light.
        bool hasLight = fx->contains("light");
        if (ImGui::Checkbox("Light", &hasLight))
            doc.setEffectValue(m_selected, "light", hasLight ? VfxJson{{"color", "tint"}, {"radius", 4}, {"intensity", 2}, {"fade_out", 0.4}} : VfxJson());
        if (hasLight && (*fx)["light"].is_object())
        {
            const VfxJson& light = (*fx)["light"];
            ImGui::Indent();
            for (const auto& f : edit::vfxLightFields())
            {
                ImGui::PushID(f.key);
                ImGui::TextUnformatted(f.key);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", f.help);
                ImGui::SameLine(110.0f);
                VfxJson v = light.contains(f.key) ? light[f.key] : VfxJson();
                FieldEdit e;
                if (std::string_view(f.key) == "color")
                {
                    VfxJson c = v.is_null() ? VfxJson("tint") : v;
                    u64 merge = 0;
                    if (colourValue("##lc", c, merge)) e = {c, merge};
                    endMerge(doc);
                }
                else e = fieldEditor(doc, f, v.is_null() ? defaultFor(f) : v, m_spriteNames, tint);
                if (e.value)
                {
                    VfxJson nl = light;
                    nl[f.key] = *e.value;
                    doc.setEffectValue(m_selected, "light", nl, e.merge);
                }
                ImGui::PopID();
            }
            ImGui::Unindent();
        }

        ImGui::SeparatorText("Emitters");
        const size_t n = doc.emitterCount(m_selected);
        for (size_t i = 0; i < n; ++i)
        {
            const VfxJson* em = doc.emitter(m_selected, i);
            std::string nm = em && em->contains("name") && (*em)["name"].is_string() ? (*em)["name"].get<std::string>() : std::format("emitter {}", i);
            std::string blend = em && em->contains("blend") && (*em)["blend"].is_string() ? (*em)["blend"].get<std::string>() : "add";
            if (ImGui::Selectable(std::format("{}  ({})##em{}", nm, blend, i).c_str(), static_cast<int>(i) == m_emitter)) m_emitter = static_cast<int>(i);
        }
        if (ImGui::Button("+ Emitter")) m_emitter = doc.addEmitter(m_selected);
        ImGui::SameLine();
        ImGui::BeginDisabled(m_emitter < 0);
        if (ImGui::Button("Duplicate##em")) m_emitter = doc.duplicateEmitter(m_selected, static_cast<size_t>(m_emitter));
        ImGui::SameLine();
        if (ImGui::Button("Delete##em") && doc.removeEmitter(m_selected, static_cast<size_t>(m_emitter))) m_emitter = std::min(m_emitter, static_cast<int>(n) - 2);
        ImGui::SameLine();
        if (ImGui::ArrowButton("##up", ImGuiDir_Up) && doc.moveEmitter(m_selected, static_cast<size_t>(m_emitter), -1)) --m_emitter;
        ImGui::SameLine();
        if (ImGui::ArrowButton("##down", ImGuiDir_Down) && doc.moveEmitter(m_selected, static_cast<size_t>(m_emitter), 1)) ++m_emitter;
        ImGui::EndDisabled();
    }
    ImGui::End();
}

void VfxTool::drawEmitterPanel(EditorContext& ctx)
{
    (void)ctx;
    if (ImGui::Begin("Emitter"))
    {
        const VfxJson* em = m_emitter >= 0 ? doc.emitter(m_selected, static_cast<size_t>(m_emitter)) : nullptr;
        if (!em)
        {
            ImGui::TextDisabled("Select an emitter in the Effect panel.");
            ImGui::End();
            return;
        }
        const size_t idx = static_cast<size_t>(m_emitter);
        std::vector<const edit::VfxFieldInfo*> missing;
        if (ImGui::BeginTable("##props", 3, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg))
        {
            ImGui::TableSetupColumn("key", ImGuiTableColumnFlags_WidthFixed, 110.0f);
            ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("x", ImGuiTableColumnFlags_WidthFixed, 22.0f);
            for (const auto& f : edit::vfxEmitterFields())
            {
                if (!em->contains(f.key))
                {
                    missing.push_back(&f);
                    continue;
                }
                ImGui::PushID(f.key);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(f.key);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", f.help);
                ImGui::TableNextColumn();
                const FieldEdit e = fieldEditor(doc, f, (*em)[f.key], m_spriteNames, tint);
                if (e.value) doc.setEmitterValue(m_selected, idx, f.key, *e.value, e.merge);
                ImGui::TableNextColumn();
                if (ImGui::SmallButton("x")) doc.setEmitterValue(m_selected, idx, f.key, VfxJson());
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove (back to the default)");
                ImGui::PopID();
                em = doc.emitter(m_selected, idx); // an edit replaces the state
                if (!em) break;
            }
            ImGui::EndTable();
        }
        if (!missing.empty() && ImGui::BeginCombo("##add", "+ property"))
        {
            for (const auto* f : missing)
            {
                if (ImGui::Selectable(f->key)) doc.setEmitterValue(m_selected, idx, f->key, defaultFor(*f));
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", f->help);
            }
            ImGui::EndCombo();
        }
    }
    ImGui::End();
}

void VfxTool::drawPreviewPanel(EditorContext& ctx)
{
    if (ImGui::Begin("Preview"))
    {
        if (ImGui::Button(playing ? "Pause" : "Play")) playing = !playing;
        ImGui::SameLine();
        if (ImGui::Button("Restart")) restart();
        ImGui::SameLine();
        if (ImGui::Button("Stop emitting") && m_handle) m_ps.stop(m_handle);
        ImGui::SameLine();
        ImGui::Checkbox("Loop", &loop);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120.0f);
        ImGui::SliderFloat("Speed", &timeScale, 0.05f, 2.0f, "%.2fx");
        ImGui::SameLine();
        if (ImGui::Button("Reload sprites")) m_spritesLoaded = false;

        ImGui::Checkbox("Move", &moving);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90.0f);
        ImGui::DragFloat("Path radius", &moveRadius, 0.05f, 0.5f, 20.0f, "%.1f m");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90.0f);
        ImGui::DragFloat("Move speed", &moveSpeed, 0.1f, 0.0f, 60.0f, "%.1f m/s");
        ImGui::SameLine();
        ImGui::Checkbox("Aim along motion", &alongMotion);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Play with the motion as the direction, like a projectile; otherwise up.");

        bool replay = false;
        replay |= ImGui::ColorEdit3("Tint", tint, ImGuiColorEditFlags_NoInputs);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The ability or status colour \"tint\" keys and lights use.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90.0f);
        ImGui::DragFloat("Radius", &radius, 0.05f, 0.0f, 30.0f, "%.1f m");
        replay |= ImGui::IsItemDeactivatedAfterEdit();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The ability radius scale_with_radius emitters scale to.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90.0f);
        ImGui::DragFloat("Height", &height, 0.05f, -5.0f, 20.0f, "%.1f m");
        if (replay) restart();

        const vfx::ParticleStats& s = m_ps.stats();
        ImGui::Text("t %.2f s   particles %u   effects %u   update %.2f ms   build %.2f ms", m_time, m_ps.particleCount(), m_ps.effectCount(), s.updateMs,
            s.buildMs);
        if (doc.dirty()) ImGui::TextDisabled("Save (Ctrl+S) to hot-reload it in a running client.");

        if (!m_problems.empty())
        {
            ImGui::SeparatorText(std::format("Problems ({})", m_problems.size()).c_str());
            for (const auto& p : m_problems) ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.4f, 1.0f), "%s", p.c_str());
        }
    }
    ImGui::End();
    (void)ctx;
}

} // namespace bq::editor
