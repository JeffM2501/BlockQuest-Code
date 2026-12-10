#include "bq/edit/AnimDocument.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace bq::edit
{

using namespace bq::model;

namespace
{

// Keeps sorted keys with distinct times; where two collide, the one flagged `preferred` stays.
void sortAndDedupe(std::vector<std::pair<Key, bool>>& keys)
{
    std::stable_sort(keys.begin(), keys.end(), [](const auto& a, const auto& b)
    { return a.first.time < b.first.time; });
    std::vector<std::pair<Key, bool>> out;
    for (auto& k : keys)
    {
        if (!out.empty() && std::abs(out.back().first.time - k.first.time) < kKeyTimeEpsilon)
        {
            if (k.second || !out.back().second) out.back() = k;
            continue;
        }
        out.push_back(k);
    }
    keys = std::move(out);
}

} // namespace

void AnimDocument::newClip(std::string name, float length, bool loop)
{
    Clip c;
    c.name = name.empty() ? std::string("clip") : std::move(name);
    c.length = std::isfinite(length) && length > 0.0f ? std::min(length, 600.0f) : 1.0f;
    c.loop = loop;
    reset(std::move(c));
}

std::string AnimDocument::open(std::span<const u8> bytes)
{
    auto r = readClip(bytes);
    if (!r.clip) return r.error;
    reset(std::move(*r.clip));
    return {};
}

bool AnimDocument::replace(Clip c, u64 mergeKey)
{
    if (!validate(c).empty()) return false;
    for (auto& t : c.tracks) sortTrack(t);
    sortEvents(c);
    edit("Replace clip", mergeKey) = std::move(c);
    return true;
}

i32 AnimDocument::findTrack(std::string_view node, Channel c) const
{
    const auto& t = state().tracks;
    for (size_t i = 0; i < t.size(); ++i)
        if (t[i].node == node && t[i].channel == c) return static_cast<i32>(i);
    return -1;
}

void AnimDocument::sortTrack(Track& t)
{
    std::vector<std::pair<Key, bool>> k;
    for (const auto& key : t.keys) k.emplace_back(key, false);
    sortAndDedupe(k);
    t.keys.clear();
    for (auto& [key, flag] : k) t.keys.push_back(key);
}

void AnimDocument::sortEvents(Clip& c)
{
    std::stable_sort(c.events.begin(), c.events.end(), [](const ClipEvent& a, const ClipEvent& b)
    { return a.time < b.time; });
}

bool AnimDocument::validRefs(std::span<const KeyRef> keys) const
{
    if (keys.empty()) return false;
    for (const auto& r : keys)
        if (r.track >= state().tracks.size() || r.key >= state().tracks[r.track].keys.size()) return false;
    return true;
}

bool AnimDocument::setKey(std::string_view node, Channel c, float time, const glm::vec4& value, Ease ease, u64 mergeKey)
{
    if (node.empty() || !std::isfinite(time)) return false;
    Key k;
    k.time = std::clamp(time, 0.0f, state().length);
    k.value = value;
    if (c == Channel::Rotation)
    {
        const float len = glm::length(value);
        if (len < 1e-6f) return false;
        k.value = value / len;
    }
    k.ease = ease;
    if (const i32 ti = findTrack(node, c); ti >= 0)
        for (const auto& existing : state().tracks[static_cast<size_t>(ti)].keys)
            if (std::abs(existing.time - k.time) < kKeyTimeEpsilon && existing.value == k.value && existing.ease == k.ease) return false;
    auto& clip = edit("Set key", mergeKey);
    i32 ti = findTrack(node, c);
    if (ti < 0)
    {
        clip.tracks.push_back({std::string(node), c, {}});
        ti = static_cast<i32>(clip.tracks.size() - 1);
    }
    auto& track = clip.tracks[static_cast<size_t>(ti)];
    std::vector<std::pair<Key, bool>> keys;
    for (const auto& key : track.keys) keys.emplace_back(key, false);
    keys.emplace_back(k, true);
    sortAndDedupe(keys);
    track.keys.clear();
    for (auto& [key, flag] : keys) track.keys.push_back(key);
    return true;
}

bool AnimDocument::keyPose(const Model& model, const Pose& pose, std::span<const i32> nodes, float time, Ease ease)
{
    auto valid = [&](i32 n)
    { return n >= 0 && static_cast<size_t>(n) < model.nodes.size() && static_cast<size_t>(n) < pose.size(); };
    if (std::none_of(nodes.begin(), nodes.end(), valid)) return false;
    const Pose rest = restPose(model);
    auto& clip = edit("Key pose");
    const float t = std::clamp(time, 0.0f, clip.length);
    for (i32 n : nodes)
    {
        if (!valid(n)) continue;
        for (Channel c : {Channel::Position, Channel::Rotation, Channel::Scale})
        {
            Key k{t, relativeValue(c, rest[static_cast<size_t>(n)], pose[static_cast<size_t>(n)]), ease};
            i32 ti = findTrack(model.nodes[static_cast<size_t>(n)].name, c);
            if (ti < 0)
            {
                clip.tracks.push_back({model.nodes[static_cast<size_t>(n)].name, c, {}});
                ti = static_cast<i32>(clip.tracks.size() - 1);
            }
            auto& track = clip.tracks[static_cast<size_t>(ti)];
            std::vector<std::pair<Key, bool>> keys;
            for (const auto& key : track.keys) keys.emplace_back(key, false);
            keys.emplace_back(k, true);
            sortAndDedupe(keys);
            track.keys.clear();
            for (auto& [key, flag] : keys) track.keys.push_back(key);
        }
    }
    return true;
}

bool AnimDocument::deleteKeys(std::span<const KeyRef> keys)
{
    if (!validRefs(keys)) return false;
    std::set<std::pair<size_t, size_t>> doomed;
    for (const auto& r : keys) doomed.insert({r.track, r.key});
    auto& clip = edit("Delete keys");
    for (size_t t = 0; t < clip.tracks.size(); ++t)
    {
        auto& k = clip.tracks[t].keys;
        std::vector<Key> keep;
        for (size_t i = 0; i < k.size(); ++i)
            if (!doomed.contains({t, i})) keep.push_back(k[i]);
        k = std::move(keep);
    }
    std::erase_if(clip.tracks, [](const Track& t)
    { return t.keys.empty(); });
    return true;
}

bool AnimDocument::moveKeys(std::span<const KeyRef> keys, float dt, u64 mergeKey)
{
    if (!validRefs(keys) || !std::isfinite(dt) || dt == 0.0f) return false;
    std::set<std::pair<size_t, size_t>> moved;
    for (const auto& r : keys) moved.insert({r.track, r.key});
    auto& clip = edit("Move keys", mergeKey);
    for (size_t t = 0; t < clip.tracks.size(); ++t)
    {
        auto& track = clip.tracks[t];
        std::vector<std::pair<Key, bool>> k;
        bool touched = false;
        for (size_t i = 0; i < track.keys.size(); ++i)
        {
            Key key = track.keys[i];
            const bool m = moved.contains({t, i});
            if (m)
            {
                key.time = std::clamp(key.time + dt, 0.0f, clip.length);
                touched = true;
            }
            k.emplace_back(key, m);
        }
        if (!touched) continue;
        sortAndDedupe(k);
        track.keys.clear();
        for (auto& [key, flag] : k) track.keys.push_back(key);
    }
    return true;
}

bool AnimDocument::setEase(std::span<const KeyRef> keys, Ease ease)
{
    if (!validRefs(keys)) return false;
    bool change = false;
    for (const auto& r : keys) change |= state().tracks[r.track].keys[r.key].ease != ease;
    if (!change) return false;
    auto& clip = edit("Set easing");
    for (const auto& r : keys) clip.tracks[r.track].keys[r.key].ease = ease;
    return true;
}

KeyClipboard AnimDocument::copyKeys(std::span<const KeyRef> keys) const
{
    KeyClipboard c;
    if (!validRefs(keys)) return c;
    float first = state().length;
    for (const auto& r : keys) first = std::min(first, state().tracks[r.track].keys[r.key].time);
    for (const auto& r : keys)
    {
        const Track& t = state().tracks[r.track];
        Key k = t.keys[r.key];
        k.time -= first;
        c.keys.push_back({t.node, t.channel, k});
    }
    return c;
}

bool AnimDocument::pasteKeys(const KeyClipboard& c, float atTime)
{
    if (c.empty() || !std::isfinite(atTime)) return false;
    auto& clip = edit("Paste keys");
    for (const auto& e : c.keys)
    {
        Key k = e.key;
        k.time = std::clamp(atTime + k.time, 0.0f, clip.length);
        i32 ti = findTrack(e.node, e.channel);
        if (ti < 0)
        {
            clip.tracks.push_back({e.node, e.channel, {}});
            ti = static_cast<i32>(clip.tracks.size() - 1);
        }
        auto& track = clip.tracks[static_cast<size_t>(ti)];
        std::vector<std::pair<Key, bool>> keys;
        for (const auto& key : track.keys) keys.emplace_back(key, false);
        keys.emplace_back(k, true);
        sortAndDedupe(keys);
        track.keys.clear();
        for (auto& [key, flag] : keys) track.keys.push_back(key);
    }
    return true;
}

bool AnimDocument::removeTrack(size_t index)
{
    if (index >= state().tracks.size()) return false;
    auto& clip = edit("Remove track");
    clip.tracks.erase(clip.tracks.begin() + static_cast<std::ptrdiff_t>(index));
    return true;
}

bool AnimDocument::setLength(float length, bool scaleKeys)
{
    if (!std::isfinite(length) || length <= 0.0f || length > 600.0f || length == state().length) return false;
    const float old = state().length;
    auto& clip = edit("Clip length");
    clip.length = length;
    if (scaleKeys)
    {
        const float k = length / old;
        for (auto& t : clip.tracks)
        {
            for (auto& key : t.keys) key.time = std::min(key.time * k, length);
            sortTrack(t);
        }
        for (auto& e : clip.events) e.time = std::min(e.time * k, length);
    }
    else
    {
        for (auto& t : clip.tracks) std::erase_if(t.keys, [&](const Key& key)
        { return key.time > length + kKeyTimeEpsilon; });
        std::erase_if(clip.tracks, [](const Track& t)
        { return t.keys.empty(); });
        std::erase_if(clip.events, [&](const ClipEvent& e)
        { return e.time > length + kKeyTimeEpsilon; });
    }
    return true;
}

bool AnimDocument::setLoop(bool loop)
{
    if (state().loop == loop) return false;
    edit("Loop").loop = loop;
    return true;
}

bool AnimDocument::rename(std::string_view name)
{
    if (name.empty() || state().name == name) return false;
    edit("Rename clip").name = std::string(name);
    return true;
}

bool AnimDocument::addEvent(const ClipEvent& e)
{
    if (e.name.empty() || !std::isfinite(e.time)) return false;
    auto& clip = edit("Add event");
    ClipEvent c = e;
    c.time = std::clamp(c.time, 0.0f, clip.length);
    clip.events.push_back(std::move(c));
    sortEvents(clip);
    return true;
}

bool AnimDocument::removeEvent(size_t index)
{
    if (index >= state().events.size()) return false;
    auto& clip = edit("Remove event");
    clip.events.erase(clip.events.begin() + static_cast<std::ptrdiff_t>(index));
    return true;
}

bool AnimDocument::setEvent(size_t index, const ClipEvent& e, u64 mergeKey)
{
    if (index >= state().events.size() || e.name.empty() || !std::isfinite(e.time)) return false;
    ClipEvent c = e;
    c.time = std::clamp(c.time, 0.0f, state().length);
    if (state().events[index] == c) return false;
    auto& clip = edit("Edit event", mergeKey);
    clip.events[index] = std::move(c);
    sortEvents(clip);
    return true;
}

} // namespace bq::edit
