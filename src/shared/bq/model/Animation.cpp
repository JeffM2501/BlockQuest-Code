#include "bq/model/Animation.h"

#include "bq/core/BinaryIO.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <set>
#include <utility>

namespace bq::model
{

namespace
{

constexpr u32 kMaxKeysPerTrack = 1u << 20;
constexpr u32 kMaxWrapsReported = 4; // a huge frame step fires each event at most this often

glm::quat toQuat(const glm::vec4& v) { return glm::quat(v.w, v.x, v.y, v.z); }
glm::vec4 fromQuat(const glm::quat& q) { return {q.x, q.y, q.z, q.w}; }

// Shortest-arc spherical blend.
glm::quat slerpShort(const glm::quat& a, glm::quat b, float t)
{
    if (glm::dot(a, b) < 0.0f) b = -b;
    return glm::normalize(glm::slerp(a, b, t));
}

glm::vec4 catmullRom(const glm::vec4& p0, const glm::vec4& p1, const glm::vec4& p2, const glm::vec4& p3, float t)
{
    const float t2 = t * t, t3 = t2 * t;
    return 0.5f * ((2.0f * p1) + (-p0 + p2) * t + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2 + (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t3);
}

bool finite4(const glm::vec4& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w); }

} // namespace

glm::vec4 identityValue(Channel c)
{
    switch (c)
    {
        case Channel::Position: return {0, 0, 0, 0};
        case Channel::Rotation: return {0, 0, 0, 1};
        case Channel::Scale: return {1, 1, 1, 0};
    }
    return {0, 0, 0, 0};
}

glm::vec4 relativeValue(Channel c, const NodeTransform& rest, const NodeTransform& local)
{
    switch (c)
    {
        case Channel::Position: return glm::vec4(local.position - rest.position, 0.0f);
        case Channel::Rotation: return fromQuat(glm::normalize(glm::inverse(rest.rotation) * local.rotation));
        case Channel::Scale:
        {
            auto div = [](float a, float b)
            { return std::abs(b) > 1e-6f ? a / b : 1.0f; };
            return {div(local.scale.x, rest.scale.x), div(local.scale.y, rest.scale.y), div(local.scale.z, rest.scale.z), 0.0f};
        }
    }
    return {};
}

void applyChannel(Channel c, const glm::vec4& v, NodeTransform& t)
{
    switch (c)
    {
        case Channel::Position: t.position += glm::vec3(v); break;
        case Channel::Rotation: t.rotation = glm::normalize(t.rotation * toQuat(v)); break;
        case Channel::Scale: t.scale *= glm::vec3(v); break;
    }
}

glm::vec4 sampleTrack(const Track& t, float time)
{
    const auto& k = t.keys;
    if (k.empty()) return identityValue(t.channel);
    if (k.size() == 1 || time <= k.front().time) return k.front().value;
    if (time >= k.back().time) return k.back().value;
    const auto it = std::upper_bound(k.begin(), k.end(), time, [](float v, const Key& key)
    { return v < key.time; });
    const size_t i = static_cast<size_t>(it - k.begin()) - 1;
    const Key& a = k[i];
    const Key& b = k[i + 1];
    float u = (time - a.time) / std::max(1e-6f, b.time - a.time);
    const bool rot = t.channel == Channel::Rotation;
    switch (a.ease)
    {
        case Ease::Step: return a.value;
        case Ease::EaseInOut: u = u * u * (3.0f - 2.0f * u); break;
        case Ease::Cubic:
        {
            glm::vec4 p0 = i > 0 ? k[i - 1].value : a.value;
            glm::vec4 p1 = a.value;
            glm::vec4 p2 = b.value;
            glm::vec4 p3 = i + 2 < k.size() ? k[i + 2].value : b.value;
            if (rot)
            {
                // Same hemisphere as p1 so the spline doesn't take the long way round.
                if (glm::dot(p0, p1) < 0.0f) p0 = -p0;
                if (glm::dot(p2, p1) < 0.0f) p2 = -p2;
                if (glm::dot(p3, p2) < 0.0f) p3 = -p3;
                return fromQuat(glm::normalize(toQuat(catmullRom(p0, p1, p2, p3, u))));
            }
            return catmullRom(p0, p1, p2, p3, u);
        }
        case Ease::Linear: break;
    }
    if (rot) return fromQuat(slerpShort(toQuat(a.value), toQuat(b.value), u));
    return glm::mix(a.value, b.value, u);
}

ClipBinding bindClip(const Clip& clip, const Model& model)
{
    ClipBinding b;
    b.trackNode.reserve(clip.tracks.size());
    std::set<std::string, std::less<>> missing;
    for (const auto& t : clip.tracks)
    {
        const i32 n = model.findNode(t.node);
        b.trackNode.push_back(n);
        if (n < 0 && missing.insert(t.node).second) b.missing.push_back(t.node);
    }
    return b;
}

float clipTime(const Clip& clip, float time)
{
    if (clip.length <= 0.0f) return 0.0f;
    if (clip.loop)
    {
        float t = std::fmod(time, clip.length);
        return t < 0.0f ? t + clip.length : t;
    }
    return std::clamp(time, 0.0f, clip.length);
}

void samplePose(const Clip& clip, const ClipBinding& binding, const Model& model, float time, Pose& out)
{
    out = restPose(model);
    const float t = clipTime(clip, time);
    for (size_t i = 0; i < clip.tracks.size() && i < binding.trackNode.size(); ++i)
    {
        const i32 n = binding.trackNode[i];
        if (n < 0 || static_cast<size_t>(n) >= out.size()) continue;
        applyChannel(clip.tracks[i].channel, sampleTrack(clip.tracks[i], t), out[static_cast<size_t>(n)]);
    }
}

void blendPoses(Pose& a, const Pose& b, float weight, std::span<const u8> mask)
{
    const float w = std::clamp(weight, 0.0f, 1.0f);
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i)
    {
        if (!mask.empty() && (i >= mask.size() || !mask[i])) continue;
        a[i].position = glm::mix(a[i].position, b[i].position, w);
        a[i].rotation = slerpShort(a[i].rotation, b[i].rotation, w);
        a[i].scale = glm::mix(a[i].scale, b[i].scale, w);
    }
}

void collectEvents(const Clip& clip, float from, float to, u32 wraps, std::vector<const ClipEvent*>& out)
{
    if (wraps == 0)
    {
        for (const auto& e : clip.events)
            if (e.time > from && e.time <= to) out.push_back(&e);
        return;
    }
    for (const auto& e : clip.events)
        if (e.time > from) out.push_back(&e);
    for (u32 p = 1; p < std::min(wraps, kMaxWrapsReported); ++p)
        for (const auto& e : clip.events) out.push_back(&e);
    for (const auto& e : clip.events)
        if (e.time <= to) out.push_back(&e);
}

std::string validate(const Clip& c)
{
    if (c.name.empty()) return "clip has no name";
    if (!std::isfinite(c.length) || c.length <= 0.0f || c.length > 600.0f) return "clip length must be between 0 and 600 seconds";
    std::set<std::pair<std::string, u8>> seen;
    for (size_t i = 0; i < c.tracks.size(); ++i)
    {
        const Track& t = c.tracks[i];
        const std::string where = std::format("track {} ({} {})", i, t.node, channelName(t.channel));
        if (t.node.empty()) return std::format("track {} has no node", i);
        if (static_cast<u8>(t.channel) >= kChannelCount) return where + ": unknown channel";
        if (!seen.insert({t.node, static_cast<u8>(t.channel)}).second) return where + ": duplicate track";
        if (t.keys.empty()) return where + ": no keys";
        if (t.keys.size() > kMaxKeysPerTrack) return where + ": too many keys";
        for (size_t k = 0; k < t.keys.size(); ++k)
        {
            const Key& key = t.keys[k];
            if (!std::isfinite(key.time) || key.time < 0.0f || key.time > c.length + 1e-4f) return where + std::format(": key {} is outside the clip", k);
            if (k > 0 && !(key.time > t.keys[k - 1].time)) return where + std::format(": key {} is not after the one before (keys out of order)", k);
            if (static_cast<u8>(key.ease) >= kEaseCount) return where + ": unknown easing";
            if (!finite4(key.value)) return where + ": a value is not a finite number";
            if (t.channel == Channel::Rotation && std::abs(glm::length(key.value) - 1.0f) > 1e-3f) return where + ": rotation key is not a unit quaternion";
        }
    }
    for (size_t i = 0; i < c.events.size(); ++i)
    {
        const ClipEvent& e = c.events[i];
        if (e.name.empty()) return std::format("event {} has no name", i);
        if (!std::isfinite(e.time) || e.time < 0.0f || e.time > c.length + 1e-4f) return std::format("event {} '{}' is outside the clip", i, e.name);
        if (i > 0 && e.time < c.events[i - 1].time) return "events must be sorted by time";
    }
    return {};
}

// Layout (little-endian): "BQAN" u16 version u16 flags (bit 0 = loop)
//   str name, f32 length
//   u16 nodeCount { str }                       node names the tracks refer to
//   u16 trackCount { u16 node, u8 channel, u32 keyCount { f32 time, u8 ease, f32 x, y, z [, w] } }
//   u16 eventCount { f32 time, str name, str tag }
std::vector<u8> writeClip(const Clip& c)
{
    std::vector<std::string> nodes;
    auto nodeIndex = [&](const std::string& n)
    {
        for (size_t i = 0; i < nodes.size(); ++i)
            if (nodes[i] == n) return static_cast<u16>(i);
        nodes.push_back(n);
        return static_cast<u16>(nodes.size() - 1);
    };
    std::vector<u16> trackNodes;
    for (const auto& t : c.tracks) trackNodes.push_back(nodeIndex(t.node));

    std::vector<u8> out;
    BinaryWriter w(out);
    w.magic("BQAN");
    w.u16v(kClipFormatVersion);
    w.u16v(c.loop ? 1 : 0);
    w.str(c.name);
    w.f32v(c.length);
    w.u16v(static_cast<u16>(nodes.size()));
    for (const auto& n : nodes) w.str(n);
    w.u16v(static_cast<u16>(c.tracks.size()));
    for (size_t i = 0; i < c.tracks.size(); ++i)
    {
        const Track& t = c.tracks[i];
        w.u16v(trackNodes[i]);
        w.u8v(static_cast<u8>(t.channel));
        w.u32v(static_cast<u32>(t.keys.size()));
        const int comps = t.channel == Channel::Rotation ? 4 : 3;
        for (const auto& k : t.keys)
        {
            w.f32v(k.time);
            w.u8v(static_cast<u8>(k.ease));
            for (int a = 0; a < comps; ++a) w.f32v(k.value[a]);
        }
    }
    w.u16v(static_cast<u16>(c.events.size()));
    for (const auto& e : c.events)
    {
        w.f32v(e.time);
        w.str(e.name);
        w.str(e.tag);
    }
    return out;
}

ClipReadResult readClip(std::span<const u8> data)
{
    ClipReadResult res;
    BinaryReader r(data);
    if (!r.expectMagic("BQAN"))
    {
        res.error = "not an animation file (expected BQAN)";
        return res;
    }
    const u16 version = r.u16v();
    const u16 flags = r.u16v();
    if (!r.ok() || version == 0 || version > kClipFormatVersion)
    {
        res.error = std::format("unsupported animation version {} (this build reads up to {})", version, kClipFormatVersion);
        return res;
    }
    Clip c;
    c.loop = (flags & 1u) != 0;
    c.name = r.str();
    c.length = r.f32v();
    std::vector<std::string> nodes(r.u16v());
    for (auto& n : nodes) n = r.str();
    c.tracks.resize(r.u16v());
    for (auto& t : c.tracks)
    {
        if (!r.ok()) break;
        const u16 node = r.u16v();
        if (node >= nodes.size())
        {
            res.error = "track refers to a node outside the node table";
            return res;
        }
        t.node = nodes[node];
        const u8 ch = r.u8v();
        if (ch >= kChannelCount)
        {
            res.error = "unknown channel";
            return res;
        }
        t.channel = static_cast<Channel>(ch);
        const u32 count = r.u32v();
        const int comps = t.channel == Channel::Rotation ? 4 : 3;
        if (count > kMaxKeysPerTrack || static_cast<size_t>(count) * static_cast<size_t>(5 + 4 * comps) > r.remaining())
        {
            res.error = "animation file is truncated";
            return res;
        }
        t.keys.resize(count);
        for (auto& k : t.keys)
        {
            k.time = r.f32v();
            k.ease = static_cast<Ease>(r.u8v());
            k.value = identityValue(t.channel);
            for (int a = 0; a < comps; ++a) k.value[a] = r.f32v();
        }
    }
    c.events.resize(r.ok() ? r.u16v() : 0);
    for (auto& e : c.events)
    {
        if (!r.ok()) break;
        e.time = r.f32v();
        e.name = r.str();
        e.tag = r.str();
    }
    if (!r.ok())
    {
        res.error = "animation file is truncated";
        return res;
    }
    if (r.remaining() != 0)
    {
        res.error = "animation file has trailing bytes";
        return res;
    }
    if (auto err = validate(c); !err.empty())
    {
        res.error = err;
        return res;
    }
    res.clip = std::move(c);
    return res;
}

std::string_view channelName(Channel c)
{
    switch (c)
    {
        case Channel::Position: return "position";
        case Channel::Rotation: return "rotation";
        case Channel::Scale: return "scale";
    }
    return "unknown";
}

std::string_view easeName(Ease e)
{
    switch (e)
    {
        case Ease::Step: return "step";
        case Ease::Linear: return "linear";
        case Ease::EaseInOut: return "ease_in_out";
        case Ease::Cubic: return "cubic";
    }
    return "unknown";
}

std::string dumpClipJson(const Clip& c)
{
    using nlohmann::json;
    json j;
    j["format"] = "BQAN";
    j["version"] = kClipFormatVersion;
    j["name"] = c.name;
    j["length"] = c.length;
    j["loop"] = c.loop;
    j["tracks"] = json::array();
    for (const auto& t : c.tracks)
    {
        json keys = json::array();
        const int comps = t.channel == Channel::Rotation ? 4 : 3;
        for (const auto& k : t.keys)
        {
            json v = json::array();
            for (int a = 0; a < comps; ++a) v.push_back(k.value[a]);
            keys.push_back({{"t", k.time}, {"v", v}, {"ease", easeName(k.ease)}});
        }
        j["tracks"].push_back({{"node", t.node}, {"channel", channelName(t.channel)}, {"keys", keys}});
    }
    j["events"] = json::array();
    for (const auto& e : c.events) j["events"].push_back({{"t", e.time}, {"name", e.name}, {"tag", e.tag}});
    return j.dump(2);
}

std::optional<Channel> channelFromName(std::string_view s)
{
    for (u8 i = 0; i < kChannelCount; ++i)
        if (channelName(static_cast<Channel>(i)) == s) return static_cast<Channel>(i);
    return std::nullopt;
}

std::optional<Ease> easeFromName(std::string_view s)
{
    for (u8 i = 0; i < kEaseCount; ++i)
        if (easeName(static_cast<Ease>(i)) == s) return static_cast<Ease>(i);
    return std::nullopt;
}

ClipParseResult parseClipJson(std::string_view text)
{
    using nlohmann::json;
    const json j = json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return {std::nullopt, "not a JSON object"};
    Clip c;
    c.name = j.value("name", std::string());
    c.length = j.value("length", 1.0f);
    c.loop = j.value("loop", false);
    auto number = [](const json& v)
    { return v.is_number(); };
    if (j.contains("tracks"))
        for (const auto& tj : j["tracks"])
        {
            Track t;
            t.node = tj.value("node", std::string());
            const auto ch = channelFromName(tj.value("channel", std::string()));
            if (!ch) return {std::nullopt, "track '" + t.node + "': unknown channel"};
            t.channel = *ch;
            for (const auto& kj : tj.value("keys", json::array()))
            {
                Key k;
                k.time = kj.value("t", 0.0f);
                const auto ease = easeFromName(kj.value("ease", std::string("linear")));
                if (!ease) return {std::nullopt, "track '" + t.node + "': unknown easing"};
                k.ease = *ease;
                if (kj.contains("e") && t.channel == Channel::Rotation)
                {
                    const json& e = kj["e"];
                    if (!e.is_array() || e.size() != 3 || !std::all_of(e.begin(), e.end(), number))
                        return {std::nullopt, "track '" + t.node + "': \"e\" must be [x, y, z] degrees"};
                    const glm::quat q(glm::radians(glm::vec3(e[0].get<float>(), e[1].get<float>(), e[2].get<float>())));
                    k.value = {q.x, q.y, q.z, q.w};
                }
                else
                {
                    const json& v = kj.value("v", json());
                    const size_t comps = t.channel == Channel::Rotation ? 4 : 3;
                    if (!v.is_array() || v.size() != comps || !std::all_of(v.begin(), v.end(), number))
                        return {std::nullopt, std::format("track '{}': \"v\" needs {} numbers", t.node, comps)};
                    for (size_t a = 0; a < comps; ++a) k.value[static_cast<int>(a)] = v[a].get<float>();
                }
                t.keys.push_back(k);
            }
            c.tracks.push_back(std::move(t));
        }
    if (j.contains("events"))
        for (const auto& ej : j["events"]) c.events.push_back({ej.value("t", 0.0f), ej.value("name", std::string()), ej.value("tag", std::string())});
    if (auto err = validate(c); !err.empty()) return {std::nullopt, err};
    return {std::move(c), {}};
}

std::string dumpAssetJson(std::span<const u8> data, bool* ok)
{
    if (ok) *ok = false;
    if (data.size() >= 4 && std::equal(data.begin(), data.begin() + 4, "BQMD"))
    {
        auto r = readModel(data);
        if (!r.model) return "error: " + r.error;
        if (ok) *ok = true;
        return dumpModelJson(*r.model);
    }
    if (data.size() >= 4 && std::equal(data.begin(), data.begin() + 4, "BQAN"))
    {
        auto r = readClip(data);
        if (!r.clip) return "error: " + r.error;
        if (ok) *ok = true;
        return dumpClipJson(*r.clip);
    }
    return "error: not a model (BQMD) or animation (BQAN) file";
}

// ---- Animator ----------------------------------------------------------------------------------

void Animator::setModel(const Model* model)
{
    m_model = model;
    bind(m_base, m_base.clip);
    bind(m_prev, m_prev.clip);
    bind(m_layer, m_layer.clip);
    m_fadeLen = 0.0f;
    m_mask.clear();
    m_pose = model ? restPose(*model) : Pose{};
}

void Animator::bind(Slot& s, const Clip* clip)
{
    s.clip = clip;
    s.binding = clip && m_model ? bindClip(*clip, *m_model) : ClipBinding{};
    s.time = 0.0f;
    s.fresh = true;
}

void Animator::play(const Clip* clip, float fade, float speed, bool restart)
{
    if (clip == m_base.clip && !restart)
    {
        m_base.speed = speed;
        return;
    }
    m_prev = std::move(m_base);
    m_base = Slot{};
    bind(m_base, clip);
    m_base.speed = speed;
    m_fade = 0.0f;
    m_fadeLen = std::max(0.0f, fade);
}

void Animator::playLayer(const Clip* clip, const NodeSet* mask, float fade, float speed)
{
    bind(m_layer, clip);
    m_layer.speed = speed;
    m_mask.clear();
    if (mask && m_model)
    {
        m_mask.assign(m_model->nodes.size(), 0);
        for (u16 n : mask->nodes)
            if (n < m_mask.size()) m_mask[n] = 1;
    }
    if (!m_layerActive) m_layerWeight = 0.0f;
    m_layerActive = clip != nullptr;
    m_layerTarget = 1.0f;
    m_layerRate = fade > 0.0f ? 1.0f / fade : 1e9f;
}

void Animator::stopLayer(float fade)
{
    m_layerTarget = 0.0f;
    m_layerRate = fade > 0.0f ? 1.0f / fade : 1e9f;
}

void Animator::advance(Slot& s, float dt, bool layer, std::vector<Fired>* events)
{
    if (!s.clip) return;
    const Clip& c = *s.clip;
    const float from = s.fresh ? -1.0f : s.time;
    const float raw = s.time + dt * s.speed;
    std::vector<const ClipEvent*> hit;
    if (c.loop)
    {
        const u32 wraps = raw >= c.length ? static_cast<u32>(std::min(raw / c.length, 1e6f)) : 0;
        s.time = clipTime(c, raw);
        if (events) collectEvents(c, from, s.time, wraps, hit);
    }
    else
    {
        s.time = std::min(raw, c.length);
        if (events) collectEvents(c, from, s.time, 0, hit);
        if (layer && raw >= c.length) stopLayer(0.15f);
    }
    s.fresh = false;
    if (events)
        for (const ClipEvent* e : hit) events->push_back({e, s.clip, layer});
}

void Animator::update(float dt, std::vector<Fired>* events)
{
    advance(m_base, dt, false, events);
    advance(m_prev, dt, false, nullptr); // a clip fading out reports nothing
    if (m_layerActive) advance(m_layer, dt, true, events);
    if (!m_model) return;

    if (m_base.clip) samplePose(*m_base.clip, m_base.binding, *m_model, m_base.time, m_pose);
    else m_pose = restPose(*m_model);
    if (m_fadeLen > 0.0f && m_fade < m_fadeLen)
    {
        m_fade += dt;
        const float w = std::min(1.0f, m_fade / m_fadeLen);
        if (m_prev.clip) samplePose(*m_prev.clip, m_prev.binding, *m_model, m_prev.time, m_scratch);
        else m_scratch = restPose(*m_model);
        blendPoses(m_scratch, m_pose, w);
        std::swap(m_pose, m_scratch);
    }

    if (m_layerActive)
    {
        const float step = m_layerRate * dt;
        m_layerWeight = m_layerTarget > m_layerWeight ? std::min(m_layerTarget, m_layerWeight + step) : std::max(m_layerTarget, m_layerWeight - step);
        if (m_layerWeight <= 0.0f && m_layerTarget <= 0.0f) m_layerActive = false;
        else if (m_layer.clip)
        {
            samplePose(*m_layer.clip, m_layer.binding, *m_model, m_layer.time, m_scratch);
            blendPoses(m_pose, m_scratch, m_layerWeight, m_mask);
        }
    }
}

} // namespace bq::model
