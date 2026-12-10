#pragma once
// Runtime layerable character & mob appearance catalog (layered_textures_plan.md).
// GPU-free so it is unit-tested in Shared; consumed by both the server (validation, persistence)
// and the client (compositing into CompositeAtlasCache and customization UI).
#include "bq/core/Types.h"

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace bq::vfs
{
class Vfs;
}

namespace bq::model
{

// Deterministic FNV-1a 32-bit hash for layer/species IDs (0 reserved for "none / default").
u32 hashAppearanceId(std::string_view s);

enum class LayerBlend : u8
{
    AlphaOver = 0,
    Multiply = 1,
    Additive = 2,
};

enum class TintSource : u8
{
    None = 0,
    Skin = 1,
    Hair = 2,
    Eye = 3,
    Accent = 4,
};

struct TargetFaceDef
{
    std::string id;   // e.g. "head_front", "head_top"
    std::string node; // model node name, e.g. "head"
    u8 face = 5;      // 0..5 (+X -X +Y -Y +Z -Z); 5 = -Z (front)
};

struct FaceTextureRef
{
    std::string base;     // optional untinted base PNG (e.g. eye sclera or fixed-color accessory)
    std::string tintable; // optional tinted PNG (e.g. eye iris, hair bangs, skin shade map)
    LayerBlend blend = LayerBlend::AlphaOver;
    TintSource tint = TintSource::None;
};

struct LayerPartDef
{
    std::string id;
    u32 hash = 0;
    std::string displayName;
    std::unordered_map<std::string, FaceTextureRef> faces; // targetFaceId -> textures
};

struct SpeciesAppearanceDef
{
    std::string id;
    u32 hash = 0;
    std::vector<u32> skinPalette;
    std::vector<u32> hairPalette;
    std::vector<u32> eyePalette;
    std::vector<u32> accentPalette;

    std::vector<LayerPartDef> baseSkin;
    std::vector<LayerPartDef> complexion;
    std::vector<LayerPartDef> marking;
    std::vector<LayerPartDef> eyes;
    std::vector<LayerPartDef> brows;
    std::vector<LayerPartDef> mouth;
    std::vector<LayerPartDef> facialHair;
    std::vector<LayerPartDef> hair;
    std::vector<LayerPartDef> accessory;
};

// Compact replicated/persisted appearance configuration for any player, NPC, or mob.
// All layer IDs are FNV-1a 32-bit hashes (0 = none or species default for required layers).
struct CharacterLook
{
    u32 species = 0;
    u32 skinColor = 0xE0B48CFFu;
    u32 hairColor = 0x5E3B22FFu;
    u32 eyeColor = 0x4E392CFFu;
    u32 accentColor = 0x3A3A48FFu;

    u32 baseSkin = 0;
    u32 complexion = 0;
    u32 marking = 0;
    u32 eyes = 0;
    u32 brows = 0;
    u32 mouth = 0;
    u32 facialHair = 0;
    u32 hair = 0;
    u32 accessory = 0;
    u32 accessory2 = 0;

    friend bool operator==(const CharacterLook&, const CharacterLook&) = default;
};

struct WeightedLayerId
{
    std::string id;
    u32 hash = 0;
    int weight = 1;
};

// Optional per-creature weighted pool declared under "appearance" in creatures.json.
struct CreatureAppearanceRule
{
    std::string species;
    u32 speciesHash = 0;
    std::vector<u32> skinColors;
    std::vector<u32> hairColors;
    std::vector<u32> eyeColors;
    std::vector<u32> accentColors;

    std::vector<WeightedLayerId> baseSkin;
    std::vector<WeightedLayerId> complexion;
    std::vector<WeightedLayerId> marking;
    std::vector<WeightedLayerId> eyes;
    std::vector<WeightedLayerId> brows;
    std::vector<WeightedLayerId> mouth;
    std::vector<WeightedLayerId> facialHair;
    std::vector<WeightedLayerId> hair;
    std::vector<WeightedLayerId> accessory;
    std::vector<WeightedLayerId> accessory2;

    bool empty() const { return species.empty(); }
};

struct LayerOp
{
    std::string textureId; // relative to assets:/textures/models/layers/ (without .png)
    u32 tint = 0xFFFFFFFFu;
    LayerBlend blend = LayerBlend::AlphaOver;
};

// Ordered stack of layers affecting one specific (node, face), with a deterministic 64-bit hash.
struct FaceLayerStack
{
    std::string targetFaceId;
    std::string nodeName;
    u8 face = 5;
    u64 hash = 0;
    std::vector<LayerOp> ops;
};

class AppearanceCatalog
{
public:
    bool load(const vfs::Vfs& vfs, std::string* error = nullptr);
    bool parseJson(std::string_view text, std::string* error = nullptr);
    void clear();

    bool empty() const { return m_species.empty(); }
    const SpeciesAppearanceDef* species(std::string_view id) const;
    const SpeciesAppearanceDef* speciesByHash(u32 h) const;
    const std::vector<SpeciesAppearanceDef>& allSpecies() const { return m_species; }
    const std::vector<TargetFaceDef>& targetFaces() const { return m_targetFaces; }

    CharacterLook defaultLook(std::string_view speciesId = "humanoid") const;
    CharacterLook randomLook(std::string_view speciesId, u32 seed) const;
    CharacterLook resolveRule(const CreatureAppearanceRule& rule, u32 seed) const;
    CharacterLook sanitize(const CharacterLook& in) const;

    // Human-readable JSON serialization for SQLite persistence (string IDs + #RRGGBB colors).
    std::string serializeLookJson(const CharacterLook& look) const;
    std::optional<CharacterLook> deserializeLookJson(std::string_view jsonText) const;

    // Build per-face ordered LayerStacks for compositing. Only faces with >= 1 LayerOp are returned.
    std::vector<FaceLayerStack> buildFaceStacks(const CharacterLook& look) const;

    static u64 hashFaceStack(const std::vector<LayerOp>& ops);

private:
    std::vector<TargetFaceDef> m_targetFaces;
    std::unordered_map<std::string, size_t> m_faceIndex;
    std::vector<SpeciesAppearanceDef> m_species;
    std::unordered_map<u32, size_t> m_speciesByHash;
};

// Parse an optional "appearance" JSON object from a creature definition.
CreatureAppearanceRule parseCreatureAppearanceRule(std::string_view jsonObjText);

} // namespace bq::model
