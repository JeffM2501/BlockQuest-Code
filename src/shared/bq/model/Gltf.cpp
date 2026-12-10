#include "bq/model/Gltf.h"

#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <functional>

namespace bq::model
{

namespace
{

using json = nlohmann::json;

constexpr u32 kGlbMagic = 0x46546C67;  // "glTF"
constexpr u32 kChunkJson = 0x4E4F534A; // "JSON"
constexpr u32 kChunkBin = 0x004E4942;  // "BIN\0"

// `obj[key]` by reference (json::value copies the whole array: a big file has thousands of
// accessors), or an empty array / object when it's missing or the wrong kind.
const json& member(const json& obj, const char* key, bool array = true)
{
    static const json kArray = json::array(), kObject = json::object();
    if (obj.is_object())
        if (auto it = obj.find(key); it != obj.end() && (array ? it->is_array() : it->is_object())) return *it;
    return array ? kArray : kObject;
}

u32 readU32(std::span<const u8> b, size_t at)
{
    u32 v = 0;
    std::memcpy(&v, b.data() + at, 4);
    return v;
}

std::vector<u8> decodeBase64(std::string_view s)
{
    auto val = [](char c) -> int
    {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+' || c == '-') return 62;
        if (c == '/' || c == '_') return 63;
        return -1;
    };
    std::vector<u8> out;
    u32 acc = 0;
    int bits = 0;
    for (char c : s)
    {
        const int v = val(c);
        if (v < 0) continue;
        acc = (acc << 6) | static_cast<u32>(v);
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            out.push_back(static_cast<u8>((acc >> bits) & 0xFF));
        }
    }
    return out;
}

struct Reader
{
    const json& j;
    std::vector<std::vector<u8>> buffers;
    std::string err;

    // Accessor `index` as floats, `comps` per element (normalized integers become -1..1 / 0..1).
    bool floats(i64 index, int comps, std::vector<float>& out)
    {
        const auto& accs = member(j, "accessors");
        if (index < 0 || static_cast<size_t>(index) >= accs.size()) return fail("accessor " + std::to_string(index) + " missing");
        const json& a = accs[static_cast<size_t>(index)];
        if (a.contains("sparse")) return fail("sparse accessors aren't supported");
        static const std::pair<const char*, int> kTypes[] = {{"SCALAR", 1}, {"VEC2", 2}, {"VEC3", 3}, {"VEC4", 4}, {"MAT4", 16}};
        int n = 0;
        for (const auto& [name, c] : kTypes)
            if (a.value("type", std::string()) == name) n = c;
        if (n != comps) return fail("accessor " + std::to_string(index) + ": expected " + std::to_string(comps) + " components");
        const int ct = a.value("componentType", 0);
        const int size = ct == 5126 ? 4 : (ct == 5122 || ct == 5123) ? 2 : (ct == 5120 || ct == 5121) ? 1 : 0;
        if (!size) return fail("accessor " + std::to_string(index) + ": unsupported component type " + std::to_string(ct));
        const size_t count = a.value("count", size_t{0});
        out.assign(count * static_cast<size_t>(n), 0.0f);
        if (!a.contains("bufferView")) return true; // all zeros
        const auto& views = member(j, "bufferViews");
        const size_t vi = a["bufferView"].get<size_t>();
        if (vi >= views.size()) return fail("bufferView missing");
        const json& v = views[vi];
        const size_t bi = v.value("buffer", size_t{0});
        if (bi >= buffers.size()) return fail("buffer missing");
        const auto& buf = buffers[bi];
        const size_t base = v.value("byteOffset", size_t{0}) + a.value("byteOffset", size_t{0});
        const size_t elem = static_cast<size_t>(size * n);
        const size_t stride = v.value("byteStride", elem);
        if (count && base + stride * (count - 1) + elem > buf.size()) return fail("accessor " + std::to_string(index) + " runs past its buffer");
        const bool norm = a.value("normalized", false) || ct != 5126;
        for (size_t i = 0; i < count; ++i)
            for (int c = 0; c < n; ++c)
            {
                const u8* p = buf.data() + base + stride * i + static_cast<size_t>(c * size);
                float f = 0.0f;
                switch (ct)
                {
                    case 5126: std::memcpy(&f, p, 4); break;
                    case 5122: { i16 x; std::memcpy(&x, p, 2); f = norm ? std::max(x / 32767.0f, -1.0f) : x; break; }
                    case 5123: { u16 x; std::memcpy(&x, p, 2); f = norm ? x / 65535.0f : x; break; }
                    case 5120: { i8 x; std::memcpy(&x, p, 1); f = norm ? std::max(x / 127.0f, -1.0f) : x; break; }
                    case 5121: { u8 x = *p; f = norm ? x / 255.0f : x; break; }
                }
                out[i * static_cast<size_t>(n) + static_cast<size_t>(c)] = f;
            }
        return true;
    }
    bool fail(std::string e)
    {
        if (err.empty()) err = std::move(e);
        return false;
    }
};

NodeTransform nodeTransform(const json& n)
{
    NodeTransform t;
    if (n.contains("matrix") && n["matrix"].is_array() && n["matrix"].size() == 16)
    {
        float m[16];
        for (int i = 0; i < 16; ++i) m[i] = n["matrix"][static_cast<size_t>(i)].get<float>();
        return decompose(glm::make_mat4(m)); // column-major, as glTF stores it
    }
    if (auto it = n.find("translation"); it != n.end() && it->size() == 3) t.position = {(*it)[0].get<float>(), (*it)[1].get<float>(), (*it)[2].get<float>()};
    if (auto it = n.find("rotation"); it != n.end() && it->size() == 4)
        t.rotation = glm::normalize(glm::quat((*it)[3].get<float>(), (*it)[0].get<float>(), (*it)[1].get<float>(), (*it)[2].get<float>()));
    if (auto it = n.find("scale"); it != n.end() && it->size() == 3) t.scale = {(*it)[0].get<float>(), (*it)[1].get<float>(), (*it)[2].get<float>()};
    return t;
}

glm::quat quatOf(const glm::vec4& v) { return glm::quat(v.w, v.x, v.y, v.z); }

} // namespace

i32 GltfAsset::findBone(std::string_view name) const
{
    for (size_t i = 0; i < bones.size(); ++i)
        if (bones[i].name == name) return static_cast<i32>(i);
    return -1;
}

std::vector<NodeTransform> GltfAsset::restLocals() const
{
    std::vector<NodeTransform> out(bones.size());
    for (size_t i = 0; i < bones.size(); ++i) out[i] = bones[i].rest;
    return out;
}

void GltfAsset::sample(const GltfAnimation& a, float time, std::vector<NodeTransform>& local) const
{
    local.resize(bones.size()); // reused between frames: no allocation per sample
    for (size_t i = 0; i < bones.size(); ++i) local[i] = bones[i].rest;
    const float t = a.start + time;
    for (const auto& ch : a.channels)
    {
        if (ch.times.empty() || ch.bone < 0 || static_cast<size_t>(ch.bone) >= local.size()) continue;
        const bool cubic = ch.interp == GltfInterp::CubicSpline;
        auto value = [&](size_t k) { return ch.values[cubic ? k * 3 + 1 : k]; };
        glm::vec4 v;
        const size_t n = ch.times.size();
        if (t <= ch.times.front()) v = value(0);
        else if (t >= ch.times.back()) v = value(n - 1);
        else
        {
            const size_t k1 = static_cast<size_t>(std::upper_bound(ch.times.begin(), ch.times.end(), t) - ch.times.begin());
            const size_t k0 = k1 - 1;
            const float dt = ch.times[k1] - ch.times[k0];
            const float u = dt > 0.0f ? (t - ch.times[k0]) / dt : 0.0f;
            if (ch.interp == GltfInterp::Step) v = value(k0);
            else if (cubic)
            {
                const float u2 = u * u, u3 = u2 * u;
                const glm::vec4 p0 = value(k0), p1 = value(k1), m0 = ch.values[k0 * 3 + 2] * dt, m1 = ch.values[k1 * 3] * dt;
                v = (2 * u3 - 3 * u2 + 1) * p0 + (u3 - 2 * u2 + u) * m0 + (-2 * u3 + 3 * u2) * p1 + (u3 - u2) * m1;
            }
            else if (ch.path == GltfPath::Rotation)
            {
                const glm::quat q = glm::slerp(quatOf(value(k0)), quatOf(value(k1)), u);
                v = {q.x, q.y, q.z, q.w};
            }
            else v = glm::mix(value(k0), value(k1), u);
        }
        NodeTransform& lt = local[static_cast<size_t>(ch.bone)];
        switch (ch.path)
        {
            case GltfPath::Translation: lt.position = glm::vec3(v); break;
            case GltfPath::Rotation: lt.rotation = glm::normalize(quatOf(v)); break;
            case GltfPath::Scale: lt.scale = glm::vec3(v); break;
        }
    }
}

void GltfAsset::globals(const std::vector<NodeTransform>& local, std::vector<glm::mat4>& out) const
{
    out.resize(bones.size());
    for (size_t i = 0; i < bones.size(); ++i)
    {
        const glm::mat4 m = toMatrix(local[i]);
        out[i] = bones[i].parent >= 0 ? out[static_cast<size_t>(bones[i].parent)] * m : m;
    }
}

GltfReadResult readGltf(std::span<const u8> bytes, const std::filesystem::path& dir)
{
    GltfReadResult r;
    std::string jsonText;
    std::vector<u8> glbBin;
    bool haveGlbBin = false;
    if (bytes.size() >= 12 && readU32(bytes, 0) == kGlbMagic)
    {
        if (readU32(bytes, 4) != 2)
        {
            r.error = "only glTF 2.0 is supported";
            return r;
        }
        size_t at = 12;
        const size_t total = std::min<size_t>(readU32(bytes, 8), bytes.size());
        while (at + 8 <= total)
        {
            const u32 len = readU32(bytes, at), type = readU32(bytes, at + 4);
            if (at + 8 + len > total)
            {
                r.error = "a chunk runs past the end of the file";
                return r;
            }
            const auto body = bytes.subspan(at + 8, len);
            if (type == kChunkJson) jsonText.assign(body.begin(), body.end());
            else if (type == kChunkBin && !haveGlbBin)
            {
                glbBin.assign(body.begin(), body.end());
                haveGlbBin = true;
            }
            at += 8 + ((len + 3u) & ~3u);
        }
    }
    else jsonText.assign(bytes.begin(), bytes.end());

    const json j = json::parse(jsonText, nullptr, false);
    if (j.is_discarded() || !j.is_object())
    {
        r.error = "not a glTF file (no JSON)";
        return r;
    }
    Reader rd{j, {}, {}};
    const auto& bufs = member(j, "buffers");
    for (size_t i = 0; i < bufs.size(); ++i)
    {
        const std::string uri = bufs[i].value("uri", std::string());
        if (uri.empty())
        {
            if (!haveGlbBin)
            {
                r.error = "buffer " + std::to_string(i) + " has no data";
                return r;
            }
            rd.buffers.push_back(std::move(glbBin)); // one buffer uses the GLB's chunk
            haveGlbBin = false;
        }
        else if (uri.rfind("data:", 0) == 0)
        {
            const size_t comma = uri.find(',');
            rd.buffers.push_back(decodeBase64(comma == std::string::npos ? std::string_view() : std::string_view(uri).substr(comma + 1)));
        }
        else
        {
            std::ifstream in(dir / uri, std::ios::binary);
            if (!in)
            {
                r.error = "can't read the buffer file " + uri;
                return r;
            }
            rd.buffers.emplace_back(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
    }

    // Nodes, reordered parent-first.
    const auto& nodes = member(j, "nodes");
    std::vector<i32> parentOf(nodes.size(), -1);
    for (size_t i = 0; i < nodes.size(); ++i)
        for (const auto& c : member(nodes[i], "children"))
            if (c.is_number_integer() && c.get<size_t>() < nodes.size()) parentOf[c.get<size_t>()] = static_cast<i32>(i);
    std::vector<i32> order, newIndex(nodes.size(), -1);
    std::function<void(size_t)> visit = [&](size_t i)
    {
        if (newIndex[i] >= 0) return;
        newIndex[i] = static_cast<i32>(order.size());
        order.push_back(static_cast<i32>(i));
        for (const auto& c : member(nodes[i], "children"))
            if (c.is_number_integer() && c.get<size_t>() < nodes.size()) visit(c.get<size_t>());
    };
    for (size_t i = 0; i < nodes.size(); ++i)
        if (parentOf[i] < 0) visit(i);
    if (order.size() != nodes.size())
    {
        r.error = "the node tree has a cycle";
        return r;
    }
    GltfAsset asset;
    for (i32 old : order)
    {
        const json& n = nodes[static_cast<size_t>(old)];
        GltfBone b;
        b.name = n.value("name", std::string());
        if (b.name.empty()) b.name = "node" + std::to_string(old);
        b.parent = parentOf[static_cast<size_t>(old)] >= 0 ? newIndex[static_cast<size_t>(parentOf[static_cast<size_t>(old)])] : -1;
        b.rest = nodeTransform(n);
        asset.bones.push_back(std::move(b));
    }
    for (size_t i = 0; i < order.size(); ++i) asset.bones[i].mesh = nodes[static_cast<size_t>(order[i])].contains("mesh");

    // Skins: joints and their bind pose (world = inverse of the inverse bind matrix).
    const auto& skins = member(j, "skins");
    for (size_t s = 0; s < skins.size(); ++s)
    {
        const auto& joints = member(skins[s], "joints");
        std::vector<float> ibm;
        const bool haveIbm = skins[s].contains("inverseBindMatrices") && rd.floats(skins[s]["inverseBindMatrices"].get<i64>(), 16, ibm) &&
            ibm.size() >= joints.size() * 16;
        for (size_t k = 0; k < joints.size(); ++k)
        {
            const size_t old = joints[k].get<size_t>();
            if (old >= nodes.size()) continue;
            GltfBone& b = asset.bones[static_cast<size_t>(newIndex[old])];
            b.joint = true;
            if (haveIbm)
            {
                b.hasBind = true;
                b.bindGlobal = glm::inverse(glm::make_mat4(&ibm[k * 16])); // the mesh node's transform is ignored for skins
            }
        }
    }

    // Animations.
    for (const auto& a : member(j, "animations"))
    {
        GltfAnimation anim;
        anim.name = a.value("name", "animation" + std::to_string(asset.animations.size()));
        const auto& samplers = member(a, "samplers");
        float lo = 1e30f, hi = -1e30f;
        for (const auto& c : member(a, "channels"))
        {
            const json& target = member(c, "target", false);
            const std::string path = target.value("path", std::string());
            if (path != "translation" && path != "rotation" && path != "scale") continue; // morph weights
            const i64 node = target.value("node", i64{-1});
            const i64 si = c.value("sampler", i64{-1});
            if (node < 0 || static_cast<size_t>(node) >= nodes.size() || si < 0 || static_cast<size_t>(si) >= samplers.size()) continue;
            const json& s = samplers[static_cast<size_t>(si)];
            GltfChannel ch;
            ch.bone = newIndex[static_cast<size_t>(node)];
            ch.path = path == "translation" ? GltfPath::Translation : path == "rotation" ? GltfPath::Rotation : GltfPath::Scale;
            const std::string interp = s.value("interpolation", std::string("LINEAR"));
            ch.interp = interp == "STEP" ? GltfInterp::Step : interp == "CUBICSPLINE" ? GltfInterp::CubicSpline : GltfInterp::Linear;
            if (!rd.floats(s.value("input", i64{-1}), 1, ch.times))
            {
                r.error = anim.name + ": " + rd.err;
                return r;
            }
            const int comps = ch.path == GltfPath::Rotation ? 4 : 3;
            std::vector<float> vals;
            if (!rd.floats(s.value("output", i64{-1}), comps, vals))
            {
                r.error = anim.name + ": " + rd.err;
                return r;
            }
            const size_t per = ch.interp == GltfInterp::CubicSpline ? 3 : 1;
            if (vals.size() != ch.times.size() * per * static_cast<size_t>(comps))
            {
                r.error = anim.name + ": a channel's keys and values don't match";
                return r;
            }
            for (size_t i = 0; i < vals.size(); i += static_cast<size_t>(comps))
                ch.values.push_back(comps == 4 ? glm::vec4(vals[i], vals[i + 1], vals[i + 2], vals[i + 3]) : glm::vec4(vals[i], vals[i + 1], vals[i + 2], 0.0f));
            if (!ch.times.empty())
            {
                lo = std::min(lo, ch.times.front());
                hi = std::max(hi, ch.times.back());
            }
            anim.channels.push_back(std::move(ch));
        }
        if (anim.channels.empty()) continue;
        anim.start = lo;
        anim.length = std::max(0.0f, hi - lo);
        asset.animations.push_back(std::move(anim));
    }
    if (asset.bones.empty())
    {
        r.error = "the file has no nodes";
        return r;
    }
    for (const auto& a : asset.animations)
        for (const auto& ch : a.channels) asset.bones[static_cast<size_t>(ch.bone)].animated = true;
    bool anyMoving = false;
    for (auto& b : asset.bones)
    {
        b.bone = b.joint || b.animated;
        anyMoving |= b.bone;
    }
    for (size_t i = asset.bones.size(); i-- > 0;) // children come after parents: walk up from them
    {
        auto& b = asset.bones[i];
        if (!anyMoving) b.bone = !b.mesh;
        if (b.bone && b.parent >= 0 && !asset.bones[static_cast<size_t>(b.parent)].mesh) asset.bones[static_cast<size_t>(b.parent)].bone = true;
    }
    // Duplicate names would make the bone map ambiguous. Exporters often name a mesh after the
    // bone it rides on, so the bone keeps the name and the other gets a suffix.
    for (size_t i = 0; i < asset.bones.size(); ++i)
        for (size_t k = 0; k < asset.bones.size(); ++k)
        {
            if (k == i || asset.bones[k].name != asset.bones[i].name) continue;
            auto rank = [&](size_t b) { return (asset.bones[b].joint ? 4 : 0) + (asset.bones[b].animated ? 2 : 0) + (asset.bones[b].mesh ? 0 : 1); };
            const size_t loser = rank(i) > rank(k) || (rank(i) == rank(k) && i < k) ? k : i;
            asset.bones[loser].name += asset.bones[loser].mesh ? " (mesh)" : " #" + std::to_string(loser);
        }
    r.asset = std::move(asset);
    return r;
}

GltfReadResult readGltfFile(const std::filesystem::path& file)
{
    std::ifstream in(file, std::ios::binary);
    if (!in) return {std::nullopt, "can't read " + file.string()};
    in.seekg(0, std::ios::end);
    std::vector<u8> bytes(static_cast<size_t>(std::max<std::streamoff>(0, in.tellg())));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return readGltf(bytes, file.parent_path());
}

} // namespace bq::model
