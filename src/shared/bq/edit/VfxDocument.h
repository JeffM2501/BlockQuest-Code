#pragma once
// Editing core for the Editor's VFX tab (docs/VFX.md, docs/TOOLS_EDITOR.md): one assets/vfx/*.json
// file held as JSON, so keys the tab doesn't know about (comments) survive, with undo through
// EditDocument. Saving writes the same layout the hand-written files use: one effect key per line
// and each emitter on one (wrapped) line.
#include "bq/edit/EditDocument.h"
#include "bq/vfx/VfxDefs.h"

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

namespace bq::edit
{

using VfxJson = nlohmann::ordered_json;

class VfxDocument : public EditDocument<VfxJson>
{
public:
    void newFile();                                         // { "effects": {} }
    bool load(std::string_view text, std::string* error);   // replaces the state, clears history
    std::string save() const;                               // formatted text (LF, trailing newline)
    // Parses the current state with the game's reader. False with errors when it doesn't load.
    bool validate(vfx::VfxDefs& out, std::vector<std::string>& errors, std::string_view file = "editor") const;

    std::vector<std::string> effectIds() const;
    const VfxJson* effect(const std::string& id) const;
    const VfxJson* emitter(const std::string& id, size_t index) const;
    size_t emitterCount(const std::string& id) const;

    // Effects. False when the id is taken / missing.
    bool addEffect(const std::string& id);
    bool duplicateEffect(const std::string& from, const std::string& to);
    bool renameEffect(const std::string& from, const std::string& to);
    bool removeEffect(const std::string& id);

    // Effect keys ("cull_distance", "comment", "light"). A null value removes the key.
    // Edits with the same non-zero mergeKey in a row (a drag) are one undo step.
    bool setEffectValue(const std::string& id, const std::string& key, const VfxJson& value, u64 mergeKey = 0);
    // Emitters: a new one is a soft dot burst. Returns the new index, or -1.
    int addEmitter(const std::string& id);
    int duplicateEmitter(const std::string& id, size_t index);
    bool removeEmitter(const std::string& id, size_t index);
    bool moveEmitter(const std::string& id, size_t index, int delta);
    bool setEmitterValue(const std::string& id, size_t index, const std::string& key, const VfxJson& value, u64 mergeKey = 0);
};

// The emitter keys the Properties panel offers, in display order, with their kind.
enum class VfxField : u8 { Number, Range, Vec3, Bool, Text, Shape, Blend, Align, Sprite, Curve, Gradient };
struct VfxFieldInfo
{
    const char* key;
    VfxField kind;
    const char* help;
};
const std::vector<VfxFieldInfo>& vfxEmitterFields();
const std::vector<VfxFieldInfo>& vfxLightFields();

// Compact one-line JSON with spaces after ':' and ',' (the files' style).
std::string vfxInline(const VfxJson& j);

} // namespace bq::edit
