#include "bq/edit/ModelDocument.h"

#include <glm/common.hpp>
#include <glm/matrix.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace bq::edit
{

using namespace bq::model;

namespace
{

// Nodes in the subtree rooted at `root` (root included), in model order.
std::vector<i32> subtree(const Model& m, i32 root)
{
    std::vector<u8> in(m.nodes.size(), 0);
    std::vector<i32> out;
    in[static_cast<size_t>(root)] = 1;
    out.push_back(root);
    for (size_t i = static_cast<size_t>(root) + 1; i < m.nodes.size(); ++i)
    {
        const i32 p = m.nodes[i].parent;
        if (p >= 0 && in[static_cast<size_t>(p)])
        {
            in[i] = 1;
            out.push_back(static_cast<i32>(i));
        }
    }
    return out;
}

// Applies an old -> new index map (-1 = removed) to parents, sockets and sets.
void remap(Model& m, const std::vector<i32>& map, std::vector<ModelNode> nodes)
{
    for (auto& n : nodes)
        if (n.parent >= 0) n.parent = map[static_cast<size_t>(n.parent)];
    m.nodes = std::move(nodes);
    std::erase_if(m.sockets, [&](const Socket& s)
    { return map[static_cast<size_t>(s.node)] < 0; });
    for (auto& s : m.sockets) s.node = map[static_cast<size_t>(s.node)];
    for (auto& set : m.sets)
    {
        std::vector<u16> keep;
        for (u16 n : set.nodes)
            if (map[n] >= 0) keep.push_back(static_cast<u16>(map[n]));
        set.nodes = std::move(keep);
    }
}

} // namespace

std::string swapSideName(std::string_view name)
{
    std::string s(name);
    auto endsWith = [&](std::string_view suf)
    { return s.size() > suf.size() && s.ends_with(suf); };
    for (const auto& [a, b] : {std::pair{"_l", "_r"}, std::pair{"_r", "_l"}, std::pair{"_L", "_R"}, std::pair{"_R", "_L"}})
        if (endsWith(a)) return s.substr(0, s.size() - 2) + b;
    for (const auto& [a, b] : {std::pair{"left", "right"}, std::pair{"right", "left"}})
        if (const auto pos = s.find(a); pos != std::string::npos) return s.substr(0, pos) + b + s.substr(pos + std::string_view(a).size());
    return s;
}

void ModelDocument::newModel()
{
    Model m;
    ModelNode root;
    root.name = "root";
    m.nodes.push_back(root);
    reset(std::move(m));
}

std::string ModelDocument::open(std::span<const u8> bytes)
{
    auto r = readModel(bytes);
    if (!r.model) return r.error;
    reset(std::move(*r.model));
    return {};
}

std::vector<u8> ModelDocument::save() const
{
    Model m = state();
    computeBounds(m);
    return writeModel(m);
}

std::string ModelDocument::uniqueName(std::string_view base) const
{
    std::string b = base.empty() ? std::string("node") : std::string(base);
    if (state().findNode(b) < 0) return b;
    for (int i = 2;; ++i)
        if (auto n = std::format("{}_{}", b, i); state().findNode(n) < 0) return n;
}

std::string ModelDocument::uniqueSocketName(std::string_view base) const
{
    std::string b = base.empty() ? std::string("socket") : std::string(base);
    if (!state().findSocket(b)) return b;
    for (int i = 2;; ++i)
        if (auto n = std::format("{}_{}", b, i); !state().findSocket(n)) return n;
}

ModelClipboard ModelDocument::copyNodes(i32 index) const
{
    ModelClipboard clip;
    const auto& m = state();
    if (index < 0 || index >= static_cast<i32>(m.nodes.size())) return clip;
    const auto sub = subtree(m, index);
    std::vector<i32> rel(m.nodes.size(), -1);
    clip.nodes.reserve(sub.size());
    for (size_t k = 0; k < sub.size(); ++k) rel[static_cast<size_t>(sub[k])] = static_cast<i32>(k);

    auto mapTex = [&](i16 tex) -> i16
    {
        if (tex < 0 || static_cast<size_t>(tex) >= m.textures.size()) return -1;
        const std::string& id = m.textures[static_cast<size_t>(tex)];
        auto it = std::find(clip.textures.begin(), clip.textures.end(), id);
        if (it == clip.textures.end()) it = clip.textures.insert(clip.textures.end(), id);
        return static_cast<i16>(it - clip.textures.begin());
    };

    for (i32 old : sub)
    {
        ModelNode n = m.nodes[static_cast<size_t>(old)];
        n.parent = (old == index) ? -1 : rel[static_cast<size_t>(n.parent)];
        for (auto& ft : n.faceTexture) ft.texture = mapTex(ft.texture);
        clip.nodes.push_back(std::move(n));
    }
    for (const auto& s : m.sockets)
    {
        if (s.node >= 0 && static_cast<size_t>(s.node) < rel.size() && rel[static_cast<size_t>(s.node)] >= 0)
        {
            Socket copy = s;
            copy.node = rel[static_cast<size_t>(s.node)];
            clip.sockets.push_back(std::move(copy));
        }
    }
    return clip;
}

i32 ModelDocument::pasteNodes(const ModelClipboard& clip, i32 parent)
{
    if (clip.empty()) return -1;
    const i32 count = static_cast<i32>(state().nodes.size());
    if (parent < -1 || parent >= count || state().nodes.size() + clip.nodes.size() > kMaxModelNodes) return -1;

    auto& m = edit("Paste node");
    std::vector<i16> texMap(clip.textures.size(), -1);
    for (size_t i = 0; i < clip.textures.size(); ++i)
    {
        const std::string& id = clip.textures[i];
        if (id.empty()) continue;
        auto it = std::find(m.textures.begin(), m.textures.end(), id);
        if (it == m.textures.end()) it = m.textures.insert(m.textures.end(), id);
        texMap[i] = static_cast<i16>(it - m.textures.begin());
    }

    const i32 first = static_cast<i32>(m.nodes.size());
    for (const auto& src : clip.nodes)
    {
        ModelNode n = src;
        n.name = uniqueName(n.name);
        n.parent = (src.parent < 0) ? parent : first + src.parent;
        for (auto& ft : n.faceTexture)
            ft.texture = (ft.texture >= 0 && static_cast<size_t>(ft.texture) < texMap.size()) ? texMap[static_cast<size_t>(ft.texture)] : -1;
        m.nodes.push_back(std::move(n));
    }
    for (const auto& src : clip.sockets)
    {
        if (src.node < 0 || static_cast<size_t>(src.node) >= clip.nodes.size()) continue;
        Socket s = src;
        s.name = uniqueSocketName(s.name);
        s.node = first + src.node;
        m.sockets.push_back(std::move(s));
    }
    return first;
}

i32 ModelDocument::addNode(i32 parent, Primitive primitive, std::string_view name)
{
    if (parent < -1 || parent >= static_cast<i32>(state().nodes.size()) || state().nodes.size() >= kMaxModelNodes) return -1;
    ModelNode n;
    n.name = uniqueName(name.empty() ? primitiveName(primitive) : name);
    n.parent = parent;
    n.primitive = primitive;
    if (primitive == Primitive::Plane) n.size = glm::vec3(0.25f, 0.0f, 0.25f);
    else if (primitive != Primitive::None) n.size = glm::vec3(0.25f);
    if (isRing(primitive)) n.segments = 50;
    auto& m = edit("Add node");
    m.nodes.push_back(std::move(n));
    return static_cast<i32>(m.nodes.size() - 1);
}

bool ModelDocument::removeNode(i32 index)
{
    if (index < 0 || index >= static_cast<i32>(state().nodes.size())) return false;
    const auto sub = subtree(state(), index);
    auto& m = edit("Delete node");
    std::vector<i32> map(m.nodes.size(), -1);
    std::vector<ModelNode> keep;
    size_t s = 0;
    for (size_t i = 0; i < m.nodes.size(); ++i)
    {
        if (s < sub.size() && sub[s] == static_cast<i32>(i))
        {
            ++s;
            continue;
        }
        map[i] = static_cast<i32>(keep.size());
        keep.push_back(m.nodes[i]);
    }
    remap(m, map, std::move(keep));
    return true;
}

template <class F>
i32 ModelDocument::copySubtree(Model& m, i32 index, F&& transform)
{
    const auto sub = subtree(m, index);
    if (m.nodes.size() + sub.size() > kMaxModelNodes) return -1;
    std::vector<i32> map(m.nodes.size(), -1);
    const i32 first = static_cast<i32>(m.nodes.size());
    for (i32 old : sub)
    {
        ModelNode n = m.nodes[static_cast<size_t>(old)];
        if (old != index) n.parent = map[static_cast<size_t>(n.parent)];
        transform(n, old == index);
        map[static_cast<size_t>(old)] = static_cast<i32>(m.nodes.size());
        m.nodes.push_back(std::move(n));
    }
    return first;
}

i32 ModelDocument::duplicate(i32 index)
{
    if (index < 0 || index >= static_cast<i32>(state().nodes.size())) return -1;
    auto& m = edit("Duplicate node");
    return copySubtree(m, index, [&](ModelNode& n, bool)
    { n.name = uniqueName(n.name); });
}

i32 ModelDocument::mirror(i32 index)
{
    if (index < 0 || index >= static_cast<i32>(state().nodes.size())) return -1;
    const auto sub = subtree(state(), index);
    auto& m = edit("Mirror node");
    const i32 first = copySubtree(m, index,
        [&](ModelNode& n, bool)
    {
        std::string swapped = swapSideName(n.name);
        n.name = uniqueName(swapped == n.name ? n.name + "_mirror" : swapped);
            // Reflect across the x = 0 plane: negate x, and turn rotations the other way about y and z.
        n.position.x = -n.position.x;
        n.offset.x = -n.offset.x;
        n.rotation = glm::quat(n.rotation.w, n.rotation.x, -n.rotation.y, -n.rotation.z);
        std::swap(n.faceColor[0], n.faceColor[1]);
        std::swap(n.faceTexture[0], n.faceTexture[1]);
        if (n.primitive == Primitive::Plane)
        {
            // Reflecting across x = 0 flips the plane's local +X axis relative to the geometric
            // mirror, so flip the corresponding UV axis on textured front/back faces.
            for (size_t f : {2u, 3u})
            {
                auto& ft = n.faceTexture[f];
                if (ft.texture < 0) continue;
                if ((ft.rotation & 1u) == 0u)
                {
                    ft.uv.x += ft.uv.z;
                    ft.uv.z = -ft.uv.z;
                }
                else
                {
                    ft.uv.y += ft.uv.w;
                    ft.uv.w = -ft.uv.w;
                }
            }
        }
    });
    if (first < 0) return -1;
    // Sockets on mirrored nodes come along with their side swapped.
    std::vector<Socket> extra;
    for (const auto& s : m.sockets)
    {
        const auto it = std::find(sub.begin(), sub.end(), s.node);
        if (it == sub.end()) continue;
        Socket c = s;
        c.name = swapSideName(s.name);
        if (c.name == s.name || m.findSocket(c.name)) continue;
        c.node = first + static_cast<i32>(it - sub.begin());
        c.position.x = -c.position.x;
        c.rotation = glm::quat(c.rotation.w, c.rotation.x, -c.rotation.y, -c.rotation.z);
        extra.push_back(c);
    }
    m.sockets.insert(m.sockets.end(), extra.begin(), extra.end());
    return first;
}

void ModelDocument::reorder(Model& m)
{
    const size_t n = m.nodes.size();
    std::vector<i32> map(n, -1);
    std::vector<ModelNode> out;
    out.reserve(n);
    // Repeatedly take, in model order, every node whose parent is already placed.
    while (out.size() < n)
    {
        bool progress = false;
        for (size_t i = 0; i < n; ++i)
        {
            if (map[i] >= 0) continue;
            const i32 p = m.nodes[i].parent;
            if (p >= 0 && map[static_cast<size_t>(p)] < 0) continue;
            map[i] = static_cast<i32>(out.size());
            out.push_back(m.nodes[i]);
            progress = true;
        }
        if (!progress) break; // a cycle; reparent refuses those, so this never happens
    }
    remap(m, map, std::move(out));
}

bool ModelDocument::reparent(i32 index, i32 newParent)
{
    const i32 count = static_cast<i32>(state().nodes.size());
    if (index < 0 || index >= count || newParent < -1 || newParent >= count || newParent == index) return false;
    if (state().nodes[static_cast<size_t>(index)].parent == newParent) return false;
    if (newParent >= 0)
    {
        const auto sub = subtree(state(), index);
        if (std::find(sub.begin(), sub.end(), newParent) != sub.end()) return false; // under itself
    }

    std::vector<glm::mat4> mats;
    evaluate(state(), nullptr, mats);
    const glm::mat4 world = mats[static_cast<size_t>(index)];
    glm::mat4 local = world;
    bool keepTransform = true;
    if (newParent >= 0)
    {
        const glm::mat4& parentWorld = mats[static_cast<size_t>(newParent)];
        if (std::abs(glm::determinant(parentWorld)) > 1e-12f)
            local = glm::inverse(parentWorld) * world;
        else
            keepTransform = false;
    }

    NodeTransform t;
    if (keepTransform)
    {
        t = decompose(local);
        auto finiteVec = [](const glm::vec3& v)
        { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
        auto finiteQuat = [](const glm::quat& q)
        { return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w); };
        if (!finiteVec(t.position) || !finiteVec(t.scale) || !finiteQuat(t.rotation) || glm::length(t.rotation) < 1e-3f)
            keepTransform = false;
    }

    auto& m = edit("Re-parent node");
    ModelNode& node = m.nodes[static_cast<size_t>(index)];
    node.parent = newParent;
    if (keepTransform)
    {
        node.position = t.position;
        node.rotation = t.rotation;
        node.scale = t.scale;
    }
    reorder(m);
    return true;
}

bool ModelDocument::rename(i32 index, std::string_view name)
{
    if (index < 0 || index >= static_cast<i32>(state().nodes.size()) || name.empty()) return false;
    const i32 other = state().findNode(name);
    if (other == index) return false;
    if (other >= 0) return false; // taken
    edit("Rename node").nodes[static_cast<size_t>(index)].name = std::string(name);
    return true;
}

bool ModelDocument::setNode(i32 index, const ModelNode& node, u64 mergeKey)
{
    if (index < 0 || index >= static_cast<i32>(state().nodes.size())) return false;
    ModelNode n = node;
    const ModelNode& cur = state().nodes[static_cast<size_t>(index)];
    n.name = cur.name;
    n.parent = cur.parent;
    n.rotation = glm::normalize(n.rotation);
    n.segments = std::clamp<u8>(n.segments, 3, 64);
    n.size = glm::max(n.size, glm::vec3(0.0f));
    if (n == cur) return false;
    edit("Edit node", mergeKey).nodes[static_cast<size_t>(index)] = std::move(n);
    return true;
}

bool ModelDocument::addSocket(const Socket& s)
{
    if (s.name.empty() || state().findSocket(s.name) || s.node < 0 || s.node >= static_cast<i32>(state().nodes.size())) return false;
    edit("Add socket").sockets.push_back(s);
    return true;
}

bool ModelDocument::removeSocket(size_t index)
{
    if (index >= state().sockets.size()) return false;
    auto& m = edit("Remove socket");
    m.sockets.erase(m.sockets.begin() + static_cast<std::ptrdiff_t>(index));
    return true;
}

bool ModelDocument::setSocket(size_t index, const Socket& s, u64 mergeKey)
{
    if (index >= state().sockets.size() || s.name.empty() || s.node < 0 || s.node >= static_cast<i32>(state().nodes.size())) return false;
    if (const Socket* other = state().findSocket(s.name); other && other != &state().sockets[index]) return false;
    if (state().sockets[index] == s) return false;
    Socket c = s;
    c.rotation = glm::normalize(c.rotation);
    edit("Edit socket", mergeKey).sockets[index] = std::move(c);
    return true;
}

bool ModelDocument::setNodeSet(const NodeSet& set)
{
    if (set.name.empty()) return false;
    for (u16 n : set.nodes)
        if (n >= state().nodes.size()) return false;
    NodeSet s = set;
    std::sort(s.nodes.begin(), s.nodes.end());
    s.nodes.erase(std::unique(s.nodes.begin(), s.nodes.end()), s.nodes.end());
    if (const NodeSet* cur = state().findSet(s.name); cur && *cur == s) return false;
    auto& m = edit("Edit node set");
    for (auto& existing : m.sets)
        if (existing.name == s.name)
        {
            existing = std::move(s);
            return true;
        }
    m.sets.push_back(std::move(s));
    return true;
}

bool ModelDocument::removeNodeSet(std::string_view name)
{
    if (!state().findSet(name)) return false;
    std::erase_if(edit("Remove node set").sets, [&](const NodeSet& s)
    { return s.name == name; });
    return true;
}

i32 ModelDocument::addTexture(std::string_view id)
{
    if (id.empty()) return -1;
    const auto& t = state().textures;
    if (auto it = std::find(t.begin(), t.end(), id); it != t.end()) return static_cast<i32>(it - t.begin());
    auto& m = edit("Add texture");
    m.textures.emplace_back(id);
    return static_cast<i32>(m.textures.size() - 1);
}

bool ModelDocument::setSlotColor(MaterialSlot slot, u32 rgba)
{
    const auto i = static_cast<size_t>(slot);
    if (slot == MaterialSlot::Fixed || i >= kMaterialSlotCount || state().slotColors[i] == rgba) return false;
    edit("Slot colour").slotColors[i] = rgba;
    return true;
}

} // namespace bq::edit
