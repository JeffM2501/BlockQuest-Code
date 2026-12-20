#include "bq/model/Model.h"

#include "bq/core/BinaryIO.h"

#include <glm/matrix.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <set>

namespace bq::model
{

namespace
{

void putVec3(BinaryWriter& w, const glm::vec3& v)
{
    w.f32v(v.x);
    w.f32v(v.y);
    w.f32v(v.z);
}
void putQuat(BinaryWriter& w, const glm::quat& q)
{
    w.f32v(q.x);
    w.f32v(q.y);
    w.f32v(q.z);
    w.f32v(q.w);
}
glm::vec3 getVec3(BinaryReader& r)
{
    glm::vec3 v;
    v.x = r.f32v();
    v.y = r.f32v();
    v.z = r.f32v();
    return v;
}
glm::quat getQuat(BinaryReader& r)
{
    glm::quat q;
    q.x = r.f32v();
    q.y = r.f32v();
    q.z = r.f32v();
    q.w = r.f32v();
    return q;
}
bool finite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool finite(const glm::vec4& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w); }
bool finite(const glm::quat& q) { return finite(glm::vec4(q.x, q.y, q.z, q.w)); }
bool unitQuat(const glm::quat& q) { return finite(q) && std::abs(glm::length(q) - 1.0f) < 1e-3f; }

std::string hexColor(u32 c) { return std::format("#{:08X}", c); }

} // namespace

i32 Model::findNode(std::string_view name) const
{
    for (size_t i = 0; i < nodes.size(); ++i)
        if (nodes[i].name == name) return static_cast<i32>(i);
    return -1;
}

const Socket* Model::findSocket(std::string_view name) const
{
    for (const auto& s : sockets)
        if (s.name == name) return &s;
    return nullptr;
}

const NodeSet* Model::findSet(std::string_view name) const
{
    for (const auto& s : sets)
        if (s.name == name) return &s;
    return nullptr;
}

Pose restPose(const Model& m)
{
    Pose p(m.nodes.size());
    for (size_t i = 0; i < m.nodes.size(); ++i) p[i] = {m.nodes[i].position, m.nodes[i].rotation, m.nodes[i].scale};
    return p;
}

glm::mat4 toMatrix(const NodeTransform& t)
{
    glm::mat4 m = glm::translate(glm::mat4(1.0f), t.position) * glm::mat4_cast(t.rotation);
    return glm::scale(m, t.scale);
}

void evaluate(const Model& m, const Pose* pose, std::vector<glm::mat4>& out)
{
    out.resize(m.nodes.size());
    for (size_t i = 0; i < m.nodes.size(); ++i)
    {
        const ModelNode& n = m.nodes[i];
        const NodeTransform t = pose && i < pose->size() ? (*pose)[i] : NodeTransform{n.position, n.rotation, n.scale};
        const glm::mat4 local = toMatrix(t);
        out[i] = n.parent >= 0 ? out[static_cast<size_t>(n.parent)] * local : local;
    }
}

bool evaluateBound(const Model& part, const Model& body, std::span<const glm::mat4> bodyMats, std::vector<glm::mat4>& out,
    std::span<const u8> bodyOnly, std::vector<u8>* outOnly)
{
    bool hasBoundAnchor = false;
    for (const ModelNode& n : part.nodes)
    {
        if (n.primitive == Primitive::None && n.name != "root" && body.findNode(n.name) >= 0)
        {
            hasBoundAnchor = true;
            break;
        }
    }
    if (!hasBoundAnchor) return false;

    out.resize(part.nodes.size());
    if (outOnly) outOnly->assign(part.nodes.size(), bodyOnly.empty() ? 1u : 0u);
    for (size_t i = 0; i < part.nodes.size(); ++i)
    {
        const ModelNode& n = part.nodes[i];
        const i32 bi = (n.primitive == Primitive::None && n.name != "root") ? body.findNode(n.name) : -1;
        if (bi >= 0 && static_cast<size_t>(bi) < bodyMats.size())
        {
            out[i] = bodyMats[static_cast<size_t>(bi)];
            if (outOnly && !bodyOnly.empty())
                (*outOnly)[i] = static_cast<size_t>(bi) < bodyOnly.size() ? bodyOnly[static_cast<size_t>(bi)] : 0u;
        }
        else
        {
            const glm::mat4 local = toMatrix({n.position, n.rotation, n.scale});
            out[i] = n.parent >= 0 ? out[static_cast<size_t>(n.parent)] * local : local;
            if (outOnly && !bodyOnly.empty() && n.parent >= 0)
                (*outOnly)[i] = (*outOnly)[static_cast<size_t>(n.parent)];
        }
    }
    return true;
}

glm::mat4 primitiveMatrix(const ModelNode& n, const glm::mat4& nodeMatrix)
{
    return glm::scale(glm::translate(nodeMatrix, n.offset), n.size);
}

glm::mat4 socketMatrix(const Socket& s, const std::vector<glm::mat4>& nodeMatrices)
{
    const glm::mat4 base = s.node >= 0 && static_cast<size_t>(s.node) < nodeMatrices.size() ? nodeMatrices[static_cast<size_t>(s.node)] : glm::mat4(1.0f);
    return base * toMatrix({s.position, s.rotation, glm::vec3(1.0f)});
}

NodeTransform decompose(const glm::mat4& m)
{
    NodeTransform t;
    t.position = glm::vec3(m[3]);
    for (int i = 0; i < 3; ++i) t.scale[i] = glm::length(glm::vec3(m[i]));
    glm::mat3 r;
    for (int i = 0; i < 3; ++i) r[i] = t.scale[i] > 1e-6f ? glm::vec3(m[i]) / t.scale[i] : glm::vec3(i == 0, i == 1, i == 2);
    if (glm::determinant(r) < 0.0f)
    {
        t.scale.x = -t.scale.x;
        r[0] = -r[0];
    }
    t.rotation = glm::normalize(glm::quat_cast(r));
    return t;
}

void computeBounds(Model& m)
{
    std::vector<glm::mat4> mats;
    evaluate(m, nullptr, mats);
    bool any = false;
    glm::vec3 lo(0.0f), hi(0.0f);
    for (size_t i = 0; i < m.nodes.size(); ++i)
    {
        if (m.nodes[i].primitive == Primitive::None) continue;
        const glm::mat4 pm = primitiveMatrix(m.nodes[i], mats[i]);
        const bool flat = m.nodes[i].primitive == Primitive::Plane;
        const int count = flat ? 4 : 8;
        for (int c = 0; c < count; ++c)
        {
            const glm::vec3 corner = flat ? glm::vec3((c & 1) ? 0.5f : -0.5f, 0.0f, (c & 2) ? 0.5f : -0.5f) :
                                            glm::vec3((c & 1) ? 0.5f : -0.5f, (c & 2) ? 0.5f : -0.5f, (c & 4) ? 0.5f : -0.5f);
            const glm::vec3 p = glm::vec3(pm * glm::vec4(corner, 1.0f));
            lo = any ? glm::min(lo, p) : p;
            hi = any ? glm::max(hi, p) : p;
            any = true;
        }
    }
    m.boundsMin = lo;
    m.boundsMax = hi;
}

std::string validate(const Model& m)
{
    if (m.nodes.size() > kMaxModelNodes) return std::format("too many nodes ({}, max {})", m.nodes.size(), kMaxModelNodes);
    std::set<std::string, std::less<>> names;
    for (size_t i = 0; i < m.nodes.size(); ++i)
    {
        const ModelNode& n = m.nodes[i];
        const std::string where = std::format("node {} '{}'", i, n.name);
        if (n.name.empty()) return std::format("node {} has no name", i);
        if (!names.insert(n.name).second) return where + ": duplicate name";
        if (n.parent < -1 || n.parent >= static_cast<i32>(i)) return where + ": parent must be an earlier node (parent-first order)";
        if (static_cast<u8>(n.primitive) >= kPrimitiveCount) return where + ": unknown primitive";
        if (static_cast<u8>(n.slot) >= kMaterialSlotCount) return where + ": unknown material slot";
        if (!finite(n.position) || !finite(n.scale) || !finite(n.size) || !finite(n.offset)) return where + ": a value is not a finite number";
        if (!unitQuat(n.rotation)) return where + ": rotation is not a unit quaternion";
        if (n.size.x < 0.0f || n.size.y < 0.0f || n.size.z < 0.0f) return where + ": negative size";
        if (isRing(n.primitive))
        {
            if (n.segments < 1 || n.segments > 99) return where + ": ring inner ratio must be 1..99";
        }
        else if (n.segments < 3 || n.segments > 64) return where + ": segments must be 3..64";
        for (const auto& ft : n.faceTexture)
        {
            if (ft.texture < -1 || ft.texture >= static_cast<i32>(m.textures.size())) return where + ": face texture index out of range";
            if (ft.rotation > 3) return where + ": face texture rotation must be 0..3";
            if (!finite(ft.uv)) return where + ": face texture uv is not finite";
        }
    }
    std::set<std::string, std::less<>> socketNames;
    for (const auto& s : m.sockets)
    {
        if (s.name.empty()) return "a socket has no name";
        if (!socketNames.insert(s.name).second) return "socket '" + s.name + "': duplicate name";
        if (s.node < 0 || s.node >= static_cast<i32>(m.nodes.size())) return "socket '" + s.name + "': node out of range";
        if (!finite(s.position) || !unitQuat(s.rotation)) return "socket '" + s.name + "': bad transform";
    }
    std::set<std::string, std::less<>> setNames;
    for (const auto& s : m.sets)
    {
        if (s.name.empty()) return "a node set has no name";
        if (!setNames.insert(s.name).second) return "node set '" + s.name + "': duplicate name";
        for (u16 n : s.nodes)
            if (n >= m.nodes.size()) return "node set '" + s.name + "': node out of range";
    }
    for (const auto& t : m.textures)
        if (t.empty()) return "a texture id is empty";
    return {};
}

// Layout (little-endian): "BQMD" u16 version u16 flags
//   u16 textureCount { str }
//   u16 nodeCount { str name, i32 parent, vec3 position, quat rotation, vec3 scale, u8 primitive,
//                   vec3 size, vec3 offset, u8 segments, u8 slot, u32 faceColor[6],
//                   { i16 texture, u8 rotation, vec4 uv }[6] }
//   u16 socketCount { str name, i32 node, vec3 position, quat rotation }
//   u16 setCount { str name, u16 count { u16 node } }
//   u32 slotColors[5], vec3 boundsMin, vec3 boundsMax
std::vector<u8> writeModel(const Model& m)
{
    std::vector<u8> out;
    BinaryWriter w(out);
    w.magic("BQMD");
    w.u16v(kModelFormatVersion);
    w.u16v(0);
    w.u16v(static_cast<u16>(m.textures.size()));
    for (const auto& t : m.textures) w.str(t);
    w.u16v(static_cast<u16>(m.nodes.size()));
    for (const auto& n : m.nodes)
    {
        w.str(n.name);
        w.i32v(n.parent);
        putVec3(w, n.position);
        putQuat(w, n.rotation);
        putVec3(w, n.scale);
        w.u8v(static_cast<u8>(n.primitive));
        putVec3(w, n.size);
        putVec3(w, n.offset);
        w.u8v(n.segments);
        w.u8v(static_cast<u8>(n.slot));
        for (u32 c : n.faceColor) w.u32v(c);
        for (const auto& ft : n.faceTexture)
        {
            w.u16v(static_cast<u16>(ft.texture));
            w.u8v(ft.rotation);
            for (int k = 0; k < 4; ++k) w.f32v(ft.uv[k]);
        }
    }
    w.u16v(static_cast<u16>(m.sockets.size()));
    for (const auto& s : m.sockets)
    {
        w.str(s.name);
        w.i32v(s.node);
        putVec3(w, s.position);
        putQuat(w, s.rotation);
    }
    w.u16v(static_cast<u16>(m.sets.size()));
    for (const auto& s : m.sets)
    {
        w.str(s.name);
        w.u16v(static_cast<u16>(s.nodes.size()));
        for (u16 n : s.nodes) w.u16v(n);
    }
    for (u32 c : m.slotColors) w.u32v(c);
    putVec3(w, m.boundsMin);
    putVec3(w, m.boundsMax);
    return out;
}

ModelReadResult readModel(std::span<const u8> data)
{
    ModelReadResult res;
    BinaryReader r(data);
    if (!r.expectMagic("BQMD"))
    {
        res.error = "not a model file (expected BQMD)";
        return res;
    }
    const u16 version = r.u16v();
    r.u16v(); // flags
    if (!r.ok() || version == 0 || version > kModelFormatVersion)
    {
        res.error = std::format("unsupported model version {} (this build reads up to {})", version, kModelFormatVersion);
        return res;
    }
    Model m;
    m.textures.resize(r.u16v());
    for (auto& t : m.textures) t = r.str();
    const u16 nodeCount = r.u16v();
    if (nodeCount > kMaxModelNodes)
    {
        res.error = "too many nodes";
        return res;
    }
    m.nodes.resize(nodeCount);
    for (auto& n : m.nodes)
    {
        if (!r.ok()) break;
        n.name = r.str();
        n.parent = r.i32v();
        n.position = getVec3(r);
        n.rotation = getQuat(r);
        n.scale = getVec3(r);
        n.primitive = static_cast<Primitive>(r.u8v());
        n.size = getVec3(r);
        n.offset = getVec3(r);
        n.segments = r.u8v();
        n.slot = static_cast<MaterialSlot>(r.u8v());
        for (u32& c : n.faceColor) c = r.u32v();
        for (auto& ft : n.faceTexture)
        {
            ft.texture = static_cast<i16>(r.u16v());
            ft.rotation = r.u8v();
            for (int k = 0; k < 4; ++k) ft.uv[k] = r.f32v();
        }
    }
    m.sockets.resize(r.u16v());
    for (auto& s : m.sockets)
    {
        if (!r.ok()) break;
        s.name = r.str();
        s.node = r.i32v();
        s.position = getVec3(r);
        s.rotation = getQuat(r);
    }
    m.sets.resize(r.ok() ? r.u16v() : 0);
    for (auto& s : m.sets)
    {
        if (!r.ok()) break;
        s.name = r.str();
        s.nodes.resize(r.u16v());
        for (u16& n : s.nodes) n = r.u16v();
    }
    for (u32& c : m.slotColors) c = r.u32v();
    m.boundsMin = getVec3(r);
    m.boundsMax = getVec3(r);
    if (!r.ok())
    {
        res.error = "model file is truncated";
        return res;
    }
    if (r.remaining() != 0)
    {
        res.error = "model file has trailing bytes";
        return res;
    }
    if (auto err = validate(m); !err.empty())
    {
        res.error = err;
        return res;
    }
    res.model = std::move(m);
    return res;
}

std::string_view primitiveName(Primitive p)
{
    switch (p)
    {
        case Primitive::None: return "none";
        case Primitive::Box: return "box";
        case Primitive::Wedge: return "wedge";
        case Primitive::Cylinder: return "cylinder";
        case Primitive::Sphere: return "sphere";
        case Primitive::Plane: return "plane";
        case Primitive::TriPyramid: return "tri_pyramid";
        case Primitive::Pyramid: return "pyramid";
        case Primitive::HalfCylinder: return "half_cylinder";
        case Primitive::Cone: return "cone";
        case Primitive::Ring4: return "ring_4";
        case Primitive::Ring6: return "ring_6";
        case Primitive::Ring8: return "ring_8";
    }
    return "unknown";
}

std::optional<Primitive> primitiveFromName(std::string_view s)
{
    for (u8 i = 0; i < kPrimitiveCount; ++i)
        if (primitiveName(static_cast<Primitive>(i)) == s) return static_cast<Primitive>(i);
    return std::nullopt;
}

std::string_view slotName(MaterialSlot s)
{
    switch (s)
    {
        case MaterialSlot::Fixed: return "fixed";
        case MaterialSlot::Skin: return "skin";
        case MaterialSlot::Primary: return "primary";
        case MaterialSlot::Accent: return "accent";
        case MaterialSlot::Material: return "material";
    }
    return "unknown";
}

std::optional<MaterialSlot> slotFromName(std::string_view s)
{
    for (u8 i = 0; i < kMaterialSlotCount; ++i)
        if (slotName(static_cast<MaterialSlot>(i)) == s) return static_cast<MaterialSlot>(i);
    return std::nullopt;
}

std::string dumpModelJson(const Model& m)
{
    using nlohmann::json;
    auto v3 = [](const glm::vec3& v)
    { return json::array({v.x, v.y, v.z}); };
    auto q4 = [](const glm::quat& q)
    { return json::array({q.x, q.y, q.z, q.w}); };
    json j;
    j["format"] = "BQMD";
    j["version"] = kModelFormatVersion;
    j["textures"] = m.textures;
    json slots = json::object();
    for (u8 i = 1; i < kMaterialSlotCount; ++i) slots[std::string(slotName(static_cast<MaterialSlot>(i)))] = hexColor(m.slotColors[i]);
    j["slot_colors"] = slots;
    j["nodes"] = json::array();
    for (const auto& n : m.nodes)
    {
        json nj;
        nj["name"] = n.name;
        nj["parent"] = n.parent >= 0 ? json(m.nodes[static_cast<size_t>(n.parent)].name) : json(nullptr);
        nj["position"] = v3(n.position);
        nj["rotation"] = q4(n.rotation);
        nj["scale"] = v3(n.scale);
        nj["primitive"] = primitiveName(n.primitive);
        if (n.primitive != Primitive::None)
        {
            nj["size"] = v3(n.size);
            nj["offset"] = v3(n.offset);
            if (isRound(n.primitive)) nj["segments"] = n.segments;
            else if (isRing(n.primitive)) nj["inner_ratio"] = static_cast<float>(n.segments) / 100.0f;
            nj["slot"] = slotName(n.slot);
            if (n.slot == MaterialSlot::Fixed)
            {
                const bool same = std::all_of(n.faceColor.begin(), n.faceColor.end(), [&](u32 c)
                { return c == n.faceColor[0]; });
                if (same) nj["color"] = hexColor(n.faceColor[0]);
                else
                {
                    json fc = json::array();
                    for (u32 c : n.faceColor) fc.push_back(hexColor(c));
                    nj["face_colors"] = fc;
                }
            }
            json ft = json::array();
            bool anyTex = false;
            for (const auto& t : n.faceTexture)
            {
                if (t.texture >= 0) anyTex = true;
                ft.push_back(t.texture >= 0 ? json{{"texture", m.textures[static_cast<size_t>(t.texture)]}, {"rotation", t.rotation},
                                                  {"uv", json::array({t.uv.x, t.uv.y, t.uv.z, t.uv.w})}} :
                                              json(nullptr));
            }
            if (anyTex) nj["face_textures"] = ft;
        }
        j["nodes"].push_back(nj);
    }
    j["sockets"] = json::array();
    for (const auto& s : m.sockets)
        j["sockets"].push_back({{"name", s.name}, {"node", m.nodes[static_cast<size_t>(s.node)].name}, {"position", v3(s.position)}, {"rotation", q4(s.rotation)}});
    j["sets"] = json::object();
    for (const auto& s : m.sets)
    {
        json names = json::array();
        for (u16 n : s.nodes) names.push_back(m.nodes[n].name);
        j["sets"][s.name] = names;
    }
    j["bounds"] = {{"min", v3(m.boundsMin)}, {"max", v3(m.boundsMax)}};
    return j.dump(2);
}

ModelParseResult parseModelJson(std::string_view text)
{
    using nlohmann::json;
    ModelParseResult r;
    json j = json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return {std::nullopt, "not a JSON object"};
    Model m;
    std::string err;
    auto fail = [&](std::string e)
    {
        if (err.empty()) err = std::move(e);
    };
    auto vec3 = [&](const json& v, glm::vec3 def, const char* what) -> glm::vec3
    {
        if (v.is_null()) return def;
        if (!v.is_array() || v.size() != 3 || !v[0].is_number() || !v[1].is_number() || !v[2].is_number())
        {
            fail(std::format("{}: expected [x, y, z]", what));
            return def;
        }
        return {v[0].get<float>(), v[1].get<float>(), v[2].get<float>()};
    };
    auto rotation = [&](const json& o, const char* what) -> glm::quat
    {
        if (o.contains("euler")) return glm::quat(glm::radians(vec3(o["euler"], glm::vec3(0.0f), what)));
        const json& v = o.value("rotation", json());
        if (v.is_null()) return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        if (!v.is_array() || v.size() != 4)
        {
            fail(std::format("{}: rotation must be [x, y, z, w]", what));
            return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        }
        const glm::quat q(v[3].get<float>(), v[0].get<float>(), v[1].get<float>(), v[2].get<float>());
        return std::abs(glm::length(q) - 1.0f) > 1e-4f ? glm::normalize(q) : q; // keep exact values exact
    };
    auto color = [&](const json& v, const char* what) -> u32
    {
        const std::string s = v.is_string() ? v.get<std::string>() : std::string();
        const bool ok = (s.size() == 7 || s.size() == 9) && s[0] == '#' &&
            std::all_of(s.begin() + 1, s.end(), [](char c)
        { return std::isxdigit(static_cast<unsigned char>(c)) != 0; });
        if (!ok)
        {
            fail(std::format("{}: colour must be \"#RRGGBB\" or \"#RRGGBBAA\"", what));
            return 0xFFFFFFFFu;
        }
        const u32 c = static_cast<u32>(std::stoul(s.substr(1), nullptr, 16));
        return s.size() == 7 ? (c << 8) | 0xFFu : c;
    };

    if (j.contains("textures"))
        for (const auto& t : j["textures"]) m.textures.push_back(t.get<std::string>());
    if (j.contains("slot_colors"))
        for (const auto& [k, v] : j["slot_colors"].items())
        {
            const auto slot = slotFromName(k);
            if (!slot || *slot == MaterialSlot::Fixed) fail(std::format("slot_colors: unknown slot '{}'", k));
            else m.slotColors[static_cast<size_t>(*slot)] = color(v, k.c_str());
        }
    if (!j.contains("nodes") || !j["nodes"].is_array() || j["nodes"].empty()) return {std::nullopt, "no nodes"};
    for (const auto& nj : j["nodes"])
    {
        ModelNode n;
        n.name = nj.value("name", std::string());
        const std::string what = "node '" + n.name + "'";
        if (nj.contains("parent") && !nj["parent"].is_null())
        {
            n.parent = m.findNode(nj["parent"].get<std::string>());
            if (n.parent < 0) fail(what + ": parent '" + nj["parent"].get<std::string>() + "' must come earlier");
        }
        n.position = vec3(nj.value("position", json()), glm::vec3(0.0f), what.c_str());
        n.rotation = rotation(nj, what.c_str());
        n.scale = vec3(nj.value("scale", json()), glm::vec3(1.0f), what.c_str());
        const auto prim = primitiveFromName(nj.value("primitive", std::string("none")));
        if (!prim) fail(what + ": unknown primitive");
        n.primitive = prim.value_or(Primitive::None);
        n.size = vec3(nj.value("size", json()), glm::vec3(1.0f), what.c_str());
        if (nj.contains("radius"))
        {
            if (!nj["radius"].is_number()) fail(what + ": radius must be a number");
            else n.size.x = n.size.z = nj["radius"].get<float>() * 2.0f;
        }
        if (nj.contains("height"))
        {
            if (!nj["height"].is_number()) fail(what + ": height must be a number");
            else n.size.y = nj["height"].get<float>();
        }
        n.offset = vec3(nj.value("offset", json()), glm::vec3(0.0f), what.c_str());
        if (isRing(n.primitive))
        {
            float ratio = 0.5f;
            if (nj.contains("inner_ratio"))
            {
                if (!nj["inner_ratio"].is_number()) fail(what + ": inner_ratio must be a number");
                else ratio = nj["inner_ratio"].get<float>();
            }
            else if (nj.contains("inner_radius"))
            {
                if (!nj["inner_radius"].is_number()) fail(what + ": inner_radius must be a number");
                else
                {
                    const float outer = n.size.x * 0.5f;
                    ratio = outer > 1e-6f ? nj["inner_radius"].get<float>() / outer : 0.5f;
                }
            }
            else if (nj.contains("segments"))
            {
                ratio = static_cast<float>(nj.value("segments", 50)) / 100.0f;
            }
            n.segments = static_cast<u8>(std::clamp(static_cast<int>(std::lround(ratio * 100.0f)), 1, 99));
        }
        else
        {
            n.segments = static_cast<u8>(std::clamp(nj.value("segments", 12), 3, 64));
        }
        const auto slot = slotFromName(nj.value("slot", std::string("fixed")));
        if (!slot) fail(what + ": unknown slot");
        n.slot = slot.value_or(MaterialSlot::Fixed);
        if (nj.contains("color")) n.faceColor.fill(color(nj["color"], what.c_str()));
        if (nj.contains("face_colors"))
        {
            if (!nj["face_colors"].is_array() || nj["face_colors"].size() != kFaceCount) fail(what + ": face_colors needs six colours");
            else
                for (size_t f = 0; f < kFaceCount; ++f) n.faceColor[f] = color(nj["face_colors"][f], what.c_str());
        }
        if (nj.contains("face_textures"))
        {
            const json& ft = nj["face_textures"];
            if (!ft.is_array() || ft.size() != kFaceCount) fail(what + ": face_textures needs six entries");
            else
                for (size_t f = 0; f < kFaceCount; ++f)
                {
                    if (ft[f].is_null()) continue;
                    const std::string id = ft[f].value("texture", std::string());
                    auto it = std::find(m.textures.begin(), m.textures.end(), id);
                    if (it == m.textures.end()) it = m.textures.insert(m.textures.end(), id);
                    auto& t = n.faceTexture[f];
                    t.texture = static_cast<i16>(it - m.textures.begin());
                    t.rotation = static_cast<u8>(ft[f].value("rotation", 0) & 3);
                    if (ft[f].contains("uv") && ft[f]["uv"].size() == 4)
                        t.uv = {ft[f]["uv"][0].get<float>(), ft[f]["uv"][1].get<float>(), ft[f]["uv"][2].get<float>(), ft[f]["uv"][3].get<float>()};
                }
        }
        m.nodes.push_back(std::move(n));
    }
    if (j.contains("sockets"))
        for (const auto& sj : j["sockets"])
        {
            Socket s;
            s.name = sj.value("name", std::string());
            s.node = m.findNode(sj.value("node", std::string()));
            if (s.node < 0) fail("socket '" + s.name + "': unknown node");
            s.position = vec3(sj.value("position", json()), glm::vec3(0.0f), s.name.c_str());
            s.rotation = rotation(sj, s.name.c_str());
            m.sockets.push_back(std::move(s));
        }
    if (j.contains("sets"))
        for (const auto& [name, list] : j["sets"].items())
        {
            NodeSet set;
            set.name = name;
            for (const auto& nn : list)
            {
                const i32 i = m.findNode(nn.get<std::string>());
                if (i < 0) fail("set '" + name + "': unknown node '" + nn.get<std::string>() + "'");
                else set.nodes.push_back(static_cast<u16>(i));
            }
            m.sets.push_back(std::move(set));
        }
    if (!err.empty()) return {std::nullopt, err};
    computeBounds(m);
    if (auto v = validate(m); !v.empty()) return {std::nullopt, v};
    r.model = std::move(m);
    return r;
}

} // namespace bq::model
