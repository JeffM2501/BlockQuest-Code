#include "bq/model/Retarget.h"

#include <glm/gtc/quaternion.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>

namespace bq::model
{

namespace
{

// ---- names ----------------------------------------------------------------------------------------

struct BoneName
{
    std::string core; // lower case, side and separators removed: "upperarm"
    char side = 0;    // 'l', 'r' or 0
};

BoneName parseName(std::string_view raw)
{
    // "mixamorig:LeftForeArm", "Armature|hand_L", "UpperArm.R", "Bip01 L Thigh".
    if (const size_t cut = raw.find_last_of(":|"); cut != std::string_view::npos) raw = raw.substr(cut + 1);
    std::vector<std::string> tokens;
    std::string cur;
    for (size_t i = 0; i < raw.size(); ++i)
    {
        const char c = raw[i];
        if (!std::isalnum(static_cast<unsigned char>(c)))
        {
            if (!cur.empty()) tokens.push_back(std::exchange(cur, {}));
            continue;
        }
        // camelCase boundary: "LeftForeArm" -> left, fore, arm.
        if (std::isupper(static_cast<unsigned char>(c)) && !cur.empty() && std::islower(static_cast<unsigned char>(raw[i - 1])))
            tokens.push_back(std::exchange(cur, {}));
        cur += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (!cur.empty()) tokens.push_back(cur);
    BoneName n;
    for (const auto& t : tokens)
    {
        if (t == "l" || t == "left") n.side = 'l';
        else if (t == "r" || t == "right") n.side = 'r';
        else if (t == "mixamorig" || t == "bip01" || t == "bip" || t == "def" || (t == "bone" && tokens.size() > 1)) continue;
        else n.core += t;
    }
    return n;
}

struct Slot
{
    const char* node;     // our name, without side
    bool sided;
    std::vector<const char*> names; // in order of preference
};

// The highest spine bone wins `torso` and the lowest leg bone wins `lower_leg`: the bones between
// fold into the mapped ones.
const std::vector<Slot>& slots()
{
    static const std::vector<Slot> k = {
        {"hips", false, {"hips", "hip", "pelvis", "bodylow", "lowerbody", "cog", "waist"}},
        {"torso", false, {"upperchest", "chest", "spine3", "spine2", "torso", "bodyup", "upperbody", "spine1", "spine", "abdomen"}},
        {"head", false, {"head"}},
        {"upper_arm", true, {"upperarm", "arm", "bicep", "humerus"}},
        {"lower_arm", true, {"lowerarm", "forearm", "elbow"}},
        {"hand", true, {"hand", "wrist", "palm"}},
        {"upper_leg", true, {"upperleg", "upleg", "thigh", "hip", "femur"}},
        {"lower_leg", true, {"lowerleg", "shin", "calf", "leg", "knee"}},
        {"foot", true, {"foot", "ankle"}},
    };
    return k;
}

// Slot index and preference (lower is better) for a name, or {-1, 0}.
std::pair<int, int> classify(const BoneName& n)
{
    for (size_t s = 0; s < slots().size(); ++s)
    {
        const Slot& slot = slots()[s];
        if (slot.sided != (n.side != 0)) continue;
        for (size_t p = 0; p < slot.names.size(); ++p)
        {
            const std::string_view want = slot.names[p];
            if (!n.core.starts_with(want)) continue;
            const std::string_view rest = std::string_view(n.core).substr(want.size());
            if (std::all_of(rest.begin(), rest.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); }))
                return {static_cast<int>(s), static_cast<int>(p) * 10 + static_cast<int>(rest.size())};
        }
    }
    return {-1, 0};
}

std::string lower(std::string_view s)
{
    std::string o(s);
    for (char& c : o) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return o;
}

// ---- maths ----------------------------------------------------------------------------------------

glm::quat arc(glm::vec3 from, glm::vec3 to)
{
    const float lf = glm::length(from), lt = glm::length(to);
    if (lf < 1e-6f || lt < 1e-6f) return glm::quat(1, 0, 0, 0);
    from /= lf;
    to /= lt;
    const float d = glm::dot(from, to);
    if (d > 0.999999f) return glm::quat(1, 0, 0, 0);
    if (d < -0.999999f)
    {
        glm::vec3 axis = glm::cross(glm::vec3(1, 0, 0), from);
        if (glm::length(axis) < 1e-4f) axis = glm::cross(glm::vec3(0, 1, 0), from);
        return glm::angleAxis(glm::pi<float>(), glm::normalize(axis));
    }
    const glm::vec3 c = glm::cross(from, to);
    return glm::normalize(glm::quat(1.0f + d, c.x, c.y, c.z));
}

glm::quat facingTurn(u8 f)
{
    const float a[] = {glm::pi<float>(), 0.0f, glm::half_pi<float>(), -glm::half_pi<float>()};
    return glm::angleAxis(a[std::min<u8>(f, 3)], glm::vec3(0, 1, 0));
}

float angleBetween(const glm::quat& a, const glm::quat& b)
{
    return 2.0f * std::acos(std::clamp(std::abs(glm::dot(a, b)), 0.0f, 1.0f));
}

glm::quat q4(const glm::vec4& v) { return glm::quat(v.w, v.x, v.y, v.z); }

// Drops keys that a linear blend between their neighbours already gives.
void reduceKeys(Track& t, float tol)
{
    if (t.keys.size() < 3) return;
    auto err = [&](const Key& a, const Key& b, const Key& k)
    {
        const float u = (k.time - a.time) / (b.time - a.time);
        if (t.channel == Channel::Rotation) return angleBetween(glm::slerp(q4(a.value), q4(b.value), u), q4(k.value));
        return glm::length(glm::mix(a.value, b.value, u) - k.value);
    };
    std::vector<Key> out{t.keys.front()};
    size_t a = 0;
    while (a + 1 < t.keys.size())
    {
        size_t b = a + 1;
        while (b + 1 < t.keys.size())
        {
            bool ok = true;
            for (size_t k = a + 1; k <= b && ok; ++k) ok = err(t.keys[a], t.keys[b + 1], t.keys[k]) <= tol;
            if (!ok) break;
            ++b;
        }
        out.push_back(t.keys[b]);
        a = b;
    }
    t.keys = std::move(out);
}

} // namespace

std::string standardNodeFor(std::string_view boneName)
{
    const BoneName n = parseName(boneName);
    const auto [slot, pref] = classify(n);
    if (slot < 0) return {};
    std::string s = slots()[static_cast<size_t>(slot)].node;
    if (n.side) s += std::string("_") + n.side;
    return s;
}

std::vector<i32> autoMapBones(const GltfAsset& src, const Model& model)
{
    std::vector<i32> map(model.nodes.size(), -1);
    std::vector<BoneName> names(src.bones.size());
    for (size_t b = 0; b < src.bones.size(); ++b) names[b] = parseName(src.bones[b].name);
    for (size_t n = 0; n < model.nodes.size(); ++n)
    {
        const std::string want = lower(model.nodes[n].name);
        // The same name, ignoring case and a "rig:" prefix.
        for (size_t b = 0; b < src.bones.size() && map[n] < 0; ++b)
        {
            if (!src.isBone(b)) continue;
            std::string_view bn = src.bones[b].name;
            if (const size_t cut = bn.find_last_of(":|"); cut != std::string_view::npos) bn = bn.substr(cut + 1);
            if (lower(bn) == want) map[n] = static_cast<i32>(b);
        }
        if (map[n] >= 0) continue;
        const BoneName tn = parseName(model.nodes[n].name);
        const auto [slot, unused] = classify(tn);
        if (slot < 0) continue;
        int best = 1 << 30;
        for (size_t b = 0; b < src.bones.size(); ++b)
        {
            if (names[b].side != tn.side || !src.isBone(b)) continue;
            const auto [bs, pref] = classify(names[b]);
            if (bs == slot && pref < best)
            {
                best = pref;
                map[n] = static_cast<i32>(b);
            }
        }
    }
    return map;
}

Clip retargetAnimation(const GltfAsset& src, const GltfAnimation& anim, const Model& model, const RetargetSettings& s,
    std::vector<std::string>* notes, const RetargetProgress& progress)
{
    const size_t nn = model.nodes.size();
    auto mapped = [&](size_t n) { return n < s.map.size() && s.map[n] >= 0 && static_cast<size_t>(s.map[n]) < src.bones.size(); };

    // Source reference pose (world).
    std::vector<glm::mat4> ref;
    if (s.reference == RetargetReference::Animation && s.referenceAnimation >= 0 && static_cast<size_t>(s.referenceAnimation) < src.animations.size())
    {
        std::vector<NodeTransform> l;
        src.sample(src.animations[static_cast<size_t>(s.referenceAnimation)], 0.0f, l);
        src.globals(l, ref);
    }
    else
    {
        src.globals(src.restLocals(), ref);
        if (s.reference == RetargetReference::Bind)
        {
            // Bind matrices are in the skin's space; carry them into the nodes' space through the
            // first bound joint, so unbound bones (and the node tree above the skin) still agree.
            glm::mat4 toNodes(1.0f);
            bool have = false;
            for (size_t b = 0; b < src.bones.size() && !have; ++b)
                if (src.bones[b].hasBind)
                {
                    toNodes = ref[b] * glm::inverse(src.bones[b].bindGlobal);
                    have = true;
                }
            for (size_t b = 0; b < src.bones.size(); ++b)
                if (src.bones[b].hasBind) ref[b] = toNodes * src.bones[b].bindGlobal;
        }
    }
    std::vector<glm::quat> refRot(src.bones.size());
    std::vector<glm::vec3> refPos(src.bones.size());
    const glm::quat C = facingTurn(s.sourceFacing), Ci = glm::inverse(C);
    for (size_t b = 0; b < src.bones.size(); ++b)
    {
        const NodeTransform t = decompose(ref[b]);
        refRot[b] = glm::normalize(t.rotation);
        refPos[b] = C * t.position;
    }

    // Model rest pose (model space).
    std::vector<glm::mat4> restG;
    evaluate(model, nullptr, restG);
    std::vector<glm::quat> restRot(nn);
    std::vector<glm::vec3> restPos(nn), restScale(nn);
    for (size_t n = 0; n < nn; ++n)
    {
        const NodeTransform t = decompose(restG[n]);
        restRot[n] = glm::normalize(t.rotation);
        restPos[n] = t.position;
        restScale[n] = t.scale;
    }

    // Per-node alignment: turn the model's limb so it points like the bone in the reference pose.
    std::vector<glm::quat> align(nn, glm::quat(1, 0, 0, 0));
    if (s.alignBones)
        for (size_t n = 0; n < nn; ++n)
        {
            if (!mapped(n)) continue;
            // The nearest mapped nodes below n.
            std::vector<size_t> below;
            for (size_t c = n + 1; c < nn; ++c)
            {
                if (!mapped(c)) continue;
                i32 p = model.nodes[c].parent;
                while (p >= 0 && !mapped(static_cast<size_t>(p))) p = model.nodes[static_cast<size_t>(p)].parent;
                if (p == static_cast<i32>(n)) below.push_back(c);
            }
            i32 up = model.nodes[n].parent;
            while (up >= 0 && !mapped(static_cast<size_t>(up))) up = model.nodes[static_cast<size_t>(up)].parent;
            const glm::quat inherited = up >= 0 ? align[static_cast<size_t>(up)] : glm::quat(1, 0, 0, 0);
            // The body's core keeps its own direction: a torso with one arm below it isn't a limb.
            const auto [slot, unused] = classify(parseName(model.nodes[n].name));
            if (slot >= 0 && !slots()[static_cast<size_t>(slot)].sided) continue;
            if (below.size() == 1)
            {
                const size_t c = below[0];
                const glm::vec3 ds = refPos[static_cast<size_t>(s.map[c])] - refPos[static_cast<size_t>(s.map[n])];
                const glm::vec3 dt = restPos[c] - restPos[n];
                align[n] = glm::length(ds) > 1e-5f && glm::length(dt) > 1e-5f ? arc(ds, dt) : inherited;
            }
            else if (below.empty()) align[n] = inherited; // a hand or a head follows its limb
            // Several limbs below (hips, chest): no single direction, leave it as it is.
        }

    // The moving node and its scale.
    i32 root = s.rootNode;
    if (root < 0 || static_cast<size_t>(root) >= nn || !mapped(static_cast<size_t>(root)))
    {
        // The hips. Many rigs have a root bone on the ground above them, which stays put while the hips
        // carry the whole movement; what the root bone does move, the hips below it move with it.
        root = -1;
        for (size_t n = 0; n < nn && root < 0; ++n)
            if (mapped(n) && refPos[static_cast<size_t>(s.map[n])].y > 0.05f && restPos[n].y > 0.05f) root = static_cast<i32>(n);
        for (size_t n = 0; n < nn && root < 0; ++n)
            if (mapped(n)) root = static_cast<i32>(n);
    }
    float scale = s.rootScale;
    if (root >= 0 && scale <= 0.0f)
    {
        // The two heights of the first mapped node off the ground (the hips, when the root sits at
        // the feet).
        scale = 1.0f;
        for (size_t n = 0; n < nn; ++n)
        {
            if (!mapped(n)) continue;
            const float hs = refPos[static_cast<size_t>(s.map[n])].y, ht = restPos[n].y;
            if (hs > 0.05f && ht > 0.05f)
            {
                scale = ht / hs;
                break;
            }
        }
    }

    std::vector<glm::quat> offset(nn, glm::quat(1, 0, 0, 0));
    for (size_t n = 0; n < nn && n < s.offset.size(); ++n) offset[n] = glm::quat(glm::radians(s.offset[n]));

    Clip clip;
    clip.name = anim.name;
    const float fps = std::max(1.0f, s.fps);
    clip.length = std::max(anim.length, 1.0f / fps);
    std::vector<Track> rot(nn);
    Track pos;
    for (size_t n = 0; n < nn; ++n)
    {
        rot[n].node = model.nodes[n].name;
        rot[n].channel = Channel::Rotation;
    }
    if (root >= 0)
    {
        pos.node = model.nodes[static_cast<size_t>(root)].name;
        pos.channel = Channel::Position;
    }

    const int frames = std::max(1, static_cast<int>(std::lround(anim.length * fps)));
    std::vector<NodeTransform> local;
    std::vector<glm::mat4> world;
    std::vector<glm::quat> rotNow(nn), localNow(nn);
    for (int f = 0; f <= frames; ++f)
    {
        if (progress && (f & 15) == 0 && !progress(0.9f * static_cast<float>(f) / static_cast<float>(frames + 1))) return {};
        const float t = anim.length <= 0.0f ? 0.0f : std::min(anim.length, static_cast<float>(f) / fps);
        src.sample(anim, t, local);
        src.globals(local, world);
        for (size_t n = 0; n < nn; ++n)
        {
            const ModelNode& node = model.nodes[n];
            const glm::quat parentRot = node.parent >= 0 ? rotNow[static_cast<size_t>(node.parent)] : glm::quat(1, 0, 0, 0);
            glm::quat l;
            if (mapped(n))
            {
                const size_t b = static_cast<size_t>(s.map[n]);
                const glm::quat now = glm::normalize(decompose(world[b]).rotation);
                const glm::quat delta = C * (now * glm::inverse(refRot[b])) * Ci;
                const glm::quat want = delta * glm::inverse(align[n]) * restRot[n];
                l = glm::normalize(glm::inverse(parentRot) * want);
            }
            else l = node.rotation;
            l = glm::normalize(l * offset[n]);
            localNow[n] = l;
            rotNow[n] = glm::normalize(parentRot * l);
            NodeTransform rest{node.position, node.rotation, node.scale}, cur = rest;
            cur.rotation = l;
            rot[n].keys.push_back({t, relativeValue(Channel::Rotation, rest, cur), Ease::Linear});
        }
        if (root >= 0 && s.rootMotion)
        {
            const size_t r = static_cast<size_t>(root), b = static_cast<size_t>(s.map[r]);
            glm::vec3 d = (C * glm::vec3(world[b][3]) - refPos[b]) * scale;
            if (s.inPlace) d.x = d.z = 0.0f;
            // Into the parent's space: where the parents' turns alone put the node now, and the way from
            // there to where it belongs (the parent's rotation now, its rest scale).
            const i32 p = model.nodes[r].parent;
            if (p >= 0)
            {
                glm::vec3 at = model.nodes[r].position;
                for (i32 q = p; q >= 0; q = model.nodes[static_cast<size_t>(q)].parent)
                {
                    const size_t i = static_cast<size_t>(q);
                    at = model.nodes[i].position + localNow[i] * (model.nodes[i].scale * at);
                }
                d = glm::inverse(rotNow[static_cast<size_t>(p)]) * (restPos[r] + d - at);
                d /= glm::max(glm::abs(restScale[static_cast<size_t>(p)]), glm::vec3(1e-4f));
            }
            pos.keys.push_back({t, glm::vec4(d, 0.0f), Ease::Linear});
        }
        if (anim.length <= 0.0f) break;
    }

    const float rtol = glm::radians(std::max(0.0f, s.rotationTolerance));
    for (size_t n = 0; n < nn; ++n)
    {
        Track& tr = rot[n];
        const bool still = std::all_of(tr.keys.begin(), tr.keys.end(), [&](const Key& k) { return angleBetween(q4(k.value), glm::quat(1, 0, 0, 0)) <= rtol; });
        if (still) continue; // the rest pose all along
        reduceKeys(tr, rtol);
        clip.tracks.push_back(std::move(tr));
    }
    if (!pos.keys.empty())
    {
        const bool still = std::all_of(pos.keys.begin(), pos.keys.end(), [&](const Key& k) { return glm::length(glm::vec3(k.value)) <= s.positionTolerance; });
        if (!still)
        {
            reduceKeys(pos, std::max(0.0f, s.positionTolerance));
            clip.tracks.push_back(std::move(pos));
        }
    }
    if (notes)
    {
        size_t used = 0;
        std::vector<u8> bone(src.bones.size(), 0);
        for (size_t n = 0; n < nn; ++n)
            if (mapped(n)) bone[static_cast<size_t>(s.map[n])] = 1, ++used;
        if (!used) notes->push_back("no node is mapped to a bone: the clip is the rest pose");
        size_t moved = 0, unmappedMoved = 0;
        for (const auto& ch : anim.channels)
            if (ch.bone >= 0 && static_cast<size_t>(ch.bone) < bone.size())
            {
                ++moved;
                if (!bone[static_cast<size_t>(ch.bone)]) ++unmappedMoved;
            }
        if (unmappedMoved) notes->push_back(std::to_string(unmappedMoved) + " of " + std::to_string(moved) + " animated channels are on bones no node maps to (they still turn the mapped bones below them)");
    }
    return clip;
}

std::string clipNameFor(const GltfAsset& src, size_t anim)
{
    auto base = [](std::string n)
    {
        if (const size_t cut = n.find_last_of('|'); cut != std::string::npos) n = n.substr(cut + 1);
        return n;
    };
    std::string name = base(src.animations[anim].name);
    // A prefix (up to an underscore) every animation shares: "Robot_".
    if (src.animations.size() > 1)
    {
        std::string common = name;
        for (const auto& a : src.animations)
        {
            const std::string o = base(a.name);
            size_t k = 0;
            while (k < common.size() && k < o.size() && common[k] == o[k]) ++k;
            common.resize(k);
        }
        if (const size_t us = common.find_last_of("_ -"); us != std::string::npos && us + 1 < name.size()) name = name.substr(us + 1);
    }
    // A leading frame or sort number: "1_idle".
    size_t d = 0;
    while (d < name.size() && std::isdigit(static_cast<unsigned char>(name[d]))) ++d;
    if (d && d < name.size() && (name[d] == '_' || name[d] == ' ' || name[d] == '-')) name = name.substr(d + 1);
    std::string out;
    for (char c : name)
    {
        if (std::isalnum(static_cast<unsigned char>(c))) out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        else if (!out.empty() && out.back() != '_') out += '_';
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out.empty() ? "clip" + std::to_string(anim) : out;
}

void chooseReference(const GltfAsset& src, RetargetSettings& s)
{
    s.reference = RetargetReference::Bind;
    s.referenceAnimation = -1;
    for (size_t a = 0; a < src.animations.size(); ++a)
    {
        const std::string n = clipNameFor(src, a);
        // Only names that say T-pose or bind pose: a clip called "pose" can be anything.
        if (n == "tpose" || n == "t_pose" || n == "bind" || n == "bind_pose" || n == "bindpose" || n == "rest_pose")
        {
            s.reference = RetargetReference::Animation;
            s.referenceAnimation = static_cast<i32>(a);
        }
    }
}

bool looksLooping(const Clip& c)
{
    const std::string n = lower(c.name);
    for (const char* w : {"idle", "walk", "run", "loop", "cycle", "dance", "swim", "fly", "climb", "move", "strafe"})
        if (n.find(w) != std::string::npos) return true;
    // These usually end where they start, but play once.
    for (const char* w : {"attack", "punch", "kick", "jump", "death", "die", "hit", "shoot", "cast", "wave", "yes", "no", "sit", "stand", "thumb",
             "dodge", "roll", "slam", "emote", "react", "pose"})
        if (n.find(w) != std::string::npos) return false;
    for (const auto& t : c.tracks)
    {
        if (t.keys.size() < 2) continue;
        const Key &a = t.keys.front(), &b = t.keys.back();
        if (t.channel == Channel::Rotation ? angleBetween(q4(a.value), q4(b.value)) > glm::radians(3.0f) : glm::length(a.value - b.value) > 0.02f)
            return false;
    }
    return c.length > 0.3f && !c.tracks.empty();
}

std::string retargetSettingsJson(const RetargetSettings& s, const GltfAsset& src, const Model& model)
{
    using nlohmann::ordered_json;
    ordered_json j;
    ordered_json map = ordered_json::object(), off = ordered_json::object();
    for (size_t n = 0; n < model.nodes.size(); ++n)
    {
        if (n < s.map.size() && s.map[n] >= 0 && static_cast<size_t>(s.map[n]) < src.bones.size())
            map[model.nodes[n].name] = src.bones[static_cast<size_t>(s.map[n])].name;
        if (n < s.offset.size() && s.offset[n] != glm::vec3(0.0f)) off[model.nodes[n].name] = {s.offset[n].x, s.offset[n].y, s.offset[n].z};
    }
    j["map"] = map;
    j["offsets"] = off;
    static const char* kRef[] = {"bind", "rest", "animation"};
    j["reference"] = kRef[static_cast<int>(s.reference)];
    if (s.referenceAnimation >= 0 && static_cast<size_t>(s.referenceAnimation) < src.animations.size())
        j["reference_animation"] = src.animations[static_cast<size_t>(s.referenceAnimation)].name;
    static const char* kFace[] = {"+z", "-z", "+x", "-x"};
    j["source_faces"] = kFace[std::min<u8>(s.sourceFacing, 3)];
    j["align_bones"] = s.alignBones;
    j["root_motion"] = s.rootMotion;
    j["in_place"] = s.inPlace;
    if (s.rootNode >= 0 && static_cast<size_t>(s.rootNode) < model.nodes.size()) j["root_node"] = model.nodes[static_cast<size_t>(s.rootNode)].name;
    j["root_scale"] = s.rootScale;
    j["fps"] = s.fps;
    j["rotation_tolerance"] = s.rotationTolerance;
    j["position_tolerance"] = s.positionTolerance;
    return j.dump(2);
}

bool parseRetargetSettings(std::string_view text, const GltfAsset& src, const Model& model, RetargetSettings& out)
{
    using nlohmann::json;
    const json j = json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return false;
    RetargetSettings s = out;
    s.map.assign(model.nodes.size(), -1);
    s.offset.assign(model.nodes.size(), glm::vec3(0.0f));
    if (j.contains("map") && j["map"].is_object())
        for (const auto& [node, bone] : j["map"].items())
        {
            const i32 n = model.findNode(node);
            if (n >= 0 && bone.is_string()) s.map[static_cast<size_t>(n)] = src.findBone(bone.get<std::string>());
        }
    if (j.contains("offsets") && j["offsets"].is_object())
        for (const auto& [node, v] : j["offsets"].items())
        {
            const i32 n = model.findNode(node);
            if (n >= 0 && v.is_array() && v.size() == 3) s.offset[static_cast<size_t>(n)] = {v[0].get<float>(), v[1].get<float>(), v[2].get<float>()};
        }
    const std::string ref = j.value("reference", std::string("bind"));
    s.reference = ref == "rest" ? RetargetReference::Rest : ref == "animation" ? RetargetReference::Animation : RetargetReference::Bind;
    s.referenceAnimation = -1;
    if (j.contains("reference_animation"))
        for (size_t a = 0; a < src.animations.size(); ++a)
            if (src.animations[a].name == j.value("reference_animation", std::string())) s.referenceAnimation = static_cast<i32>(a);
    const std::string face = j.value("source_faces", std::string("+z"));
    s.sourceFacing = face == "-z" ? 1 : face == "+x" ? 2 : face == "-x" ? 3 : 0;
    s.alignBones = j.value("align_bones", s.alignBones);
    s.rootMotion = j.value("root_motion", s.rootMotion);
    s.inPlace = j.value("in_place", s.inPlace);
    s.rootNode = j.contains("root_node") ? model.findNode(j.value("root_node", std::string())) : -1;
    s.rootScale = j.value("root_scale", s.rootScale);
    s.fps = j.value("fps", s.fps);
    s.rotationTolerance = j.value("rotation_tolerance", s.rotationTolerance);
    s.positionTolerance = j.value("position_tolerance", s.positionTolerance);
    out = std::move(s);
    return true;
}

} // namespace bq::model
