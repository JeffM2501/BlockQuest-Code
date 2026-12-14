#pragma once
// The Model Builder's document (Stage 7): a primitive model with node, socket and node-set
// editing and undo. Keeps nodes in parent-first order after every change, so what it saves is
// always a valid .bqmodel.
#include "bq/edit/EditDocument.h"
#include "bq/model/Model.h"

namespace bq::edit
{

// "arm_l" <-> "arm_r", "left_x" <-> "right_x"; unchanged when the name has no side.
std::string swapSideName(std::string_view name);

// A copied node subtree with its attached sockets and referenced texture ids (portable across models).
struct ModelClipboard
{
    std::vector<model::ModelNode> nodes; // parent is relative to `nodes`, or -1 for the copied root
    std::vector<model::Socket> sockets;  // node is relative to `nodes`
    std::vector<std::string> textures;   // texture ids referenced by `nodes[*].faceTexture`
    bool empty() const { return nodes.empty(); }
};

class ModelDocument : public EditDocument<model::Model>
{
public:
    // Property edits (colours, sizes, pivots) that keep the node order go straight through.
    using EditDocument::edit;
    // One root node named "root" with no primitive.
    void newModel();
    std::string open(std::span<const u8> bytes); // error, empty on success
    std::vector<u8> save() const;                // bounds recomputed

    // A name not used by any node: `base`, else base_2, base_3, ...
    std::string uniqueName(std::string_view base) const;
    // A name not used by any socket: `base`, else base_2, base_3, ...
    std::string uniqueSocketName(std::string_view base) const;

    // Copies `index`'s subtree (children, sockets and texture ids) into a portable clipboard.
    ModelClipboard copyNodes(i32 index) const;
    // Pastes a copied subtree under `parent` (-1 = root) in one undo step; returns its root or -1.
    i32 pasteNodes(const ModelClipboard& clip, i32 parent);

    // Returns the new node's index, or -1.
    i32 addNode(i32 parent, model::Primitive primitive, std::string_view name = {});
    // Removes the node and everything under it (and their sockets / set entries).
    bool removeNode(i32 index);
    // Copies the node's subtree next to it; returns the copy's root.
    i32 duplicate(i32 index);
    // Copies the subtree across the model's x = 0 plane, swapping _l / _r in names and sockets.
    i32 mirror(i32 index);
    // Moves a node under another (-1 = root), preserving its worldspace transform. Refuses cycles.
    bool reparent(i32 index, i32 newParent);
    bool rename(i32 index, std::string_view name);
    // Replaces a node's properties (name and parent are kept; use rename / reparent).
    bool setNode(i32 index, const model::ModelNode& node, u64 mergeKey = 0);

    bool addSocket(const model::Socket& s);
    bool removeSocket(size_t index);
    bool setSocket(size_t index, const model::Socket& s, u64 mergeKey = 0);

    // Adds or replaces the set with that name.
    bool setNodeSet(const model::NodeSet& set);
    bool removeNodeSet(std::string_view name);

    // Index of the texture id, adding it when new.
    i32 addTexture(std::string_view id);
    bool setSlotColor(model::MaterialSlot slot, u32 rgba);

private:
    // Rebuilds parent-first order after parents changed; remaps sockets and sets.
    static void reorder(model::Model& m);
    // Appends a copy of `index`'s subtree; `transform` may alter each copied node.
    template <class F>
    i32 copySubtree(model::Model& m, i32 index, F&& transform);
};

} // namespace bq::edit
