#include "bq/edit/VfxDocument.h"

#include <algorithm>

namespace bq::edit
{

namespace
{

constexpr size_t kLineWidth = 150;

VfxJson* effectsOf(VfxJson& root)
{
    if (!root.is_object()) return nullptr;
    auto it = root.find("effects");
    return it != root.end() && it->is_object() ? &*it : nullptr;
}

const VfxJson* effectsOf(const VfxJson& root)
{
    if (!root.is_object()) return nullptr;
    auto it = root.find("effects");
    return it != root.end() && it->is_object() ? &*it : nullptr;
}

std::string key(const std::string& k) { return VfxJson(k).dump(); }

// "{ a, b, c }" broken before an item that would run past kLineWidth; continuation lines are
// indented two more than the items' first column.
std::string wrappedObject(const VfxJson& obj, size_t indent)
{
    std::string out = "{ ";
    size_t col = indent + 2;
    bool first = true;
    for (const auto& [k, v] : obj.items())
    {
        std::string item = key(k) + ": " + vfxInline(v);
        if (!first)
        {
            out += ",";
            ++col;
            if (col + 1 + item.size() > kLineWidth)
            {
                out += "\n" + std::string(indent + 2, ' ');
                col = indent + 2;
            }
            else
            {
                out += " ";
                ++col;
            }
        }
        out += item;
        col += item.size();
        first = false;
    }
    out += first ? "}" : " }";
    return out;
}

} // namespace

std::string vfxInline(const VfxJson& j)
{
    if (j.is_object())
    {
        if (j.empty()) return "{}";
        std::string s = "{ ";
        bool first = true;
        for (const auto& [k, v] : j.items())
        {
            if (!first) s += ", ";
            s += key(k) + ": " + vfxInline(v);
            first = false;
        }
        return s + " }";
    }
    if (j.is_array())
    {
        std::string s = "[";
        for (size_t i = 0; i < j.size(); ++i) s += (i ? ", " : "") + vfxInline(j[i]);
        return s + "]";
    }
    return j.dump();
}

void VfxDocument::newFile() { reset(VfxJson{{"effects", VfxJson::object()}}); }

bool VfxDocument::load(std::string_view text, std::string* error)
{
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    VfxJson j = VfxJson::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object())
    {
        if (error) *error = "not a JSON object";
        return false;
    }
    if (!effectsOf(j))
    {
        if (error) *error = "no \"effects\" object";
        return false;
    }
    reset(std::move(j));
    return true;
}

std::string VfxDocument::save() const
{
    const VfxJson& root = state();
    std::string out = "{\n";
    size_t n = 0;
    for (const auto& [k, v] : root.items())
    {
        const bool last = ++n == root.size();
        if (k != "effects" || !v.is_object())
        {
            out += "  " + key(k) + ": " + vfxInline(v) + (last ? "\n" : ",\n");
            continue;
        }
        out += "  \"effects\": {\n";
        size_t e = 0;
        for (const auto& [id, fx] : v.items())
        {
            const bool lastFx = ++e == v.size();
            out += "    " + key(id) + ": {\n";
            size_t f = 0;
            for (const auto& [fk, fv] : fx.items())
            {
                const bool lastField = ++f == fx.size();
                if (fk == "emitters" && fv.is_array())
                {
                    out += "      \"emitters\": [\n";
                    for (size_t i = 0; i < fv.size(); ++i)
                        out += "        " + (fv[i].is_object() ? wrappedObject(fv[i], 8) : vfxInline(fv[i])) + (i + 1 < fv.size() ? ",\n" : "\n");
                    out += "      ]";
                }
                else out += "      " + key(fk) + ": " + vfxInline(fv);
                out += lastField ? "\n" : ",\n";
            }
            out += lastFx ? "    }\n" : "    },\n";
        }
        out += last ? "  }\n" : "  },\n";
    }
    return out + "}\n";
}

bool VfxDocument::validate(vfx::VfxDefs& out, std::vector<std::string>& errors, std::string_view file) const
{
    return vfx::parseVfxDefs(state().dump(), file, out, errors);
}

std::vector<std::string> VfxDocument::effectIds() const
{
    std::vector<std::string> ids;
    if (const VfxJson* fx = effectsOf(state()))
        for (const auto& [k, _] : fx->items()) ids.push_back(k);
    return ids;
}

const VfxJson* VfxDocument::effect(const std::string& id) const
{
    const VfxJson* fx = effectsOf(state());
    if (!fx) return nullptr;
    auto it = fx->find(id);
    return it != fx->end() && it->is_object() ? &*it : nullptr;
}

const VfxJson* VfxDocument::emitter(const std::string& id, size_t index) const
{
    const VfxJson* e = effect(id);
    if (!e) return nullptr;
    auto it = e->find("emitters");
    if (it == e->end() || !it->is_array() || index >= it->size()) return nullptr;
    return &(*it)[index];
}

size_t VfxDocument::emitterCount(const std::string& id) const
{
    const VfxJson* e = effect(id);
    if (!e) return 0;
    auto it = e->find("emitters");
    return it != e->end() && it->is_array() ? it->size() : 0;
}

bool VfxDocument::addEffect(const std::string& id)
{
    if (id.empty() || effect(id) || !effectsOf(state())) return false;
    VfxJson fx = {{"emitters", VfxJson::array({VfxJson{{"name", "burst"}, {"burst", 20}, {"life", {0.5, 1.0}}, {"speed", {1, 2}}}})}};
    (*effectsOf(edit("Add effect " + id)))[id] = std::move(fx);
    return true;
}

bool VfxDocument::duplicateEffect(const std::string& from, const std::string& to)
{
    const VfxJson* src = effect(from);
    if (!src || to.empty() || effect(to)) return false;
    VfxJson copy = *src;
    (*effectsOf(edit("Duplicate " + from)))[to] = std::move(copy);
    return true;
}

bool VfxDocument::renameEffect(const std::string& from, const std::string& to)
{
    if (!effect(from) || to.empty() || effect(to)) return false;
    // Keep the effect's place in the file: rebuild the object in order.
    VfxJson& fx = *effectsOf(edit("Rename " + from));
    VfxJson renamed = VfxJson::object();
    for (auto& [k, v] : fx.items()) renamed[k == from ? to : k] = std::move(v);
    fx = std::move(renamed);
    return true;
}

bool VfxDocument::removeEffect(const std::string& id)
{
    if (!effect(id)) return false;
    effectsOf(edit("Delete " + id))->erase(id);
    return true;
}

bool VfxDocument::setEffectValue(const std::string& id, const std::string& k, const VfxJson& value, u64 mergeKey)
{
    const VfxJson* e = effect(id);
    if (!e || k == "emitters") return false;
    if (value.is_null() ? !e->contains(k) : (e->contains(k) && (*e)[k] == value)) return false;
    VfxJson& fx = (*effectsOf(edit("Set " + k, mergeKey)))[id];
    if (value.is_null()) fx.erase(k);
    else fx[k] = value;
    return true;
}

int VfxDocument::addEmitter(const std::string& id)
{
    if (!effect(id)) return -1;
    VfxJson& fx = (*effectsOf(edit("Add emitter")))[id];
    if (!fx.contains("emitters") || !fx["emitters"].is_array()) fx["emitters"] = VfxJson::array();
    fx["emitters"].push_back(VfxJson{{"name", "emitter"}, {"burst", 20}, {"life", {0.5, 1.0}}, {"speed", {1, 2}}});
    return static_cast<int>(fx["emitters"].size()) - 1;
}

int VfxDocument::duplicateEmitter(const std::string& id, size_t index)
{
    const VfxJson* src = emitter(id, index);
    if (!src) return -1;
    VfxJson copy = *src;
    VfxJson& list = (*effectsOf(edit("Duplicate emitter")))[id]["emitters"];
    list.insert(list.begin() + static_cast<std::ptrdiff_t>(index) + 1, std::move(copy));
    return static_cast<int>(index) + 1;
}

bool VfxDocument::removeEmitter(const std::string& id, size_t index)
{
    if (!emitter(id, index)) return false;
    VfxJson& list = (*effectsOf(edit("Delete emitter")))[id]["emitters"];
    list.erase(list.begin() + static_cast<std::ptrdiff_t>(index));
    return true;
}

bool VfxDocument::moveEmitter(const std::string& id, size_t index, int delta)
{
    const size_t n = emitterCount(id);
    const auto to = static_cast<std::ptrdiff_t>(index) + delta;
    if (index >= n || to < 0 || to >= static_cast<std::ptrdiff_t>(n) || delta == 0) return false;
    VfxJson& list = (*effectsOf(edit("Move emitter")))[id]["emitters"];
    std::swap(list[index], list[static_cast<size_t>(to)]);
    return true;
}

bool VfxDocument::setEmitterValue(const std::string& id, size_t index, const std::string& k, const VfxJson& value, u64 mergeKey)
{
    const VfxJson* em = emitter(id, index);
    if (!em) return false;
    if (value.is_null() ? !em->contains(k) : (em->contains(k) && (*em)[k] == value)) return false;
    VfxJson& e = (*effectsOf(edit("Set " + k, mergeKey)))[id]["emitters"][index];
    if (value.is_null()) e.erase(k);
    else e[k] = value;
    return true;
}

const std::vector<VfxFieldInfo>& vfxEmitterFields()
{
    static const std::vector<VfxFieldInfo> fields = {
        {"name", VfxField::Text, "A label for the emitter (shown in errors)."},
        {"comment", VfxField::Text, "Notes; ignored by the game."},
        {"rate", VfxField::Number, "Particles per second."},
        {"burst", VfxField::Range, "Particles at the start (a number or [min, max])."},
        {"duration", VfxField::Number, "Seconds a rate emitter runs; 0 = loops forever."},
        {"delay", VfxField::Number, "Seconds before the emitter starts."},
        {"shape", VfxField::Shape, "Where particles are born."},
        {"radius", VfxField::Number, "Size of sphere, ring, cone and disc shapes (m)."},
        {"size_box", VfxField::Vec3, "Size of the box shape (m)."},
        {"angle", VfxField::Number, "Cone half-angle in degrees (0 = straight along the direction)."},
        {"surface", VfxField::Bool, "Born on the shape's surface rather than inside it."},
        {"scale_with_radius", VfxField::Bool, "Scale the shape and offset by the ability's radius."},
        {"offset", VfxField::Vec3, "Moves the shape from the effect's position (m)."},
        {"life", VfxField::Range, "Seconds each particle lives."},
        {"speed", VfxField::Range, "Speed away from the shape (m/s)."},
        {"velocity", VfxField::Vec3, "Added velocity (m/s), e.g. [0, 1, 0] to rise."},
        {"gravity", VfxField::Number, "m/s^2 downward; negative floats up."},
        {"drag", VfxField::Number, "Slows particles (per second)."},
        {"rotation", VfxField::Range, "Starting rotation in degrees."},
        {"spin", VfxField::Range, "Degrees per second."},
        {"size", VfxField::Curve, "Size over life (m): a number or [[t, size], ...]."},
        {"size_scale", VfxField::Range, "Per-particle multiplier on the size curve."},
        {"color", VfxField::Gradient, "Colour over life: \"#RRGGBB\", \"tint\" or [[t, colour], ...]."},
        {"alpha", VfxField::Curve, "Opacity over life."},
        {"intensity", VfxField::Number, "HDR brightness multiplier (glows > 1)."},
        {"sprite", VfxField::Sprite, "Image from textures/particles; none = soft dot."},
        {"frames", VfxField::Number, "Flipbook frames side by side in the sprite."},
        {"fps", VfxField::Number, "Flipbook speed; 0 = frames spread over the particle's life."},
        {"blend", VfxField::Blend, "add = glowing light; alpha = lit smoke and debris; emit = solid but unlit (flames)."},
        {"align", VfxField::Align, "camera = billboards; velocity = streaks along the motion."},
        {"stretch", VfxField::Number, "Streak length per m/s with align velocity."},
        {"local", VfxField::Bool, "Particles move with the effect (auras) instead of staying where born."},
        {"max_particles", VfxField::Number, "Cap for this emitter."},
    };
    return fields;
}

const std::vector<VfxFieldInfo>& vfxLightFields()
{
    static const std::vector<VfxFieldInfo> fields = {
        {"color", VfxField::Text, "\"#RRGGBB\" or \"tint\"."},
        {"radius", VfxField::Number, "Reach (m)."},
        {"intensity", VfxField::Number, "Brightness."},
        {"flicker", VfxField::Number, "0..1 random flicker."},
        {"fade_in", VfxField::Number, "Seconds to fade in."},
        {"fade_out", VfxField::Number, "Seconds to fade out after the particles stop."},
        {"offset", VfxField::Vec3, "From the effect's position (m)."},
    };
    return fields;
}

} // namespace bq::edit
