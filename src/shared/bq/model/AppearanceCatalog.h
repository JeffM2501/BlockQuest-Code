#pragma once
// Runtime layerable character & mob appearance catalog (2D face compositing + 3D modular hair,
// body types, and bone-bound wearable outfits).
// GPU-free so it is unit-tested in Shared; consumed by both the server (validation, persistence)
// and the client (compositing into CompositeAtlasCache, wearable model attachment, and UI).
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
    Primary = 5,
    Secondary = 6,
};

// Gameplay equipment index bitmask bits (matches Inventory.h equipIndexFor 0..8).
inline constexpr u32 kEquipBitWeapon = 1u << 0;
inline constexpr u32 kEquipBitOffhand = 1u << 1;
inline constexpr u32 kEquipBitHelm = 1u << 2;
inline constexpr u32 kEquipBitChest = 1u << 3;
inline constexpr u32 kEquipBitLegs = 1u << 4;
inline constexpr u32 kEquipBitBoots = 1u << 5;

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

struct BodyTypeDef
{
    std::string id;                // e.g. "male", "female", "heavy"
    u32 hash = 0;
    std::string displayName;       // e.g. "Athletic", "Curvy"
    std::string model;             // e.g. "humanoid", "humanoid_female"
    std::vector<std::string> fit;  // ordered fallback fit keys for model lookup (e.g. ["humanoid_female", "female"])
    std::vector<std::string> tags; // arbitrary trait/capability tags (e.g. ["facial_hair"])

    bool hasTag(std::string_view tag) const;
};

struct LayerPartDef
{
    std::string id;
    u32 hash = 0;
    std::string displayName;
    std::unordered_map<std::string, FaceTextureRef> faces; // optional 2D face layers

    // Optional 3D wearable / hair model (bone-bound or socket-attached).
    std::string model;                                   // default/fallback model
    std::unordered_map<std::string, std::string> models; // optional body-type / fit-key model overrides
    std::string socket;                                  // fallback socket name for single-origin props ("head", "back", "hand_r", "hand_l")
    TintSource primaryTint = TintSource::None;
    TintSource accentTint = TintSource::None;
    TintSource materialTint = TintSource::None;
    bool hidesHair = false;   // true for enclosed helmets / deep hoods
    bool playerChoice = true; // false for NPC/enemy-only uniforms & held props

    // Optional body-type compatibility rules (empty = compatible with all body types).
    std::vector<std::string> bodyTypes;    // allowlist of body type IDs
    std::vector<std::string> requiresTags; // body type must carry all of these tags
    std::vector<std::string> excludeTags;  // body type must carry none of these tags

    bool compatibleWith(const BodyTypeDef* bt) const;
    bool hasAnyModel() const { return !model.empty() || !models.empty(); }
    const std::string& resolveModel(const BodyTypeDef* bt, std::string_view speciesId = {}) const;
};

struct SpeciesAppearanceDef
{
    std::string id;
    u32 hash = 0;
    std::vector<BodyTypeDef> bodyTypes;
    std::vector<u32> skinPalette;
    std::vector<u32> hairPalette;
    std::vector<u32> eyePalette;
    std::vector<u32> accentPalette;
    std::vector<u32> primaryPalette;
    std::vector<u32> secondaryPalette;

    std::vector<LayerPartDef> baseSkin;
    std::vector<LayerPartDef> complexion;
    std::vector<LayerPartDef> marking;
    std::vector<LayerPartDef> eyes;
    std::vector<LayerPartDef> brows;
    std::vector<LayerPartDef> mouth;
    std::vector<LayerPartDef> facialHair;
    std::vector<LayerPartDef> hair;
    std::vector<LayerPartDef> accessory;

    // Modular 3D outfit & equipment categories.
    std::vector<LayerPartDef> headgear;
    std::vector<LayerPartDef> top;
    std::vector<LayerPartDef> hands;
    std::vector<LayerPartDef> waist;
    std::vector<LayerPartDef> legs;
    std::vector<LayerPartDef> feet;
    std::vector<LayerPartDef> back;
    std::vector<LayerPartDef> mainHand;
    std::vector<LayerPartDef> offHand;
};

// Compact replicated/persisted appearance configuration for any player, NPC, or mob.
// All layer IDs are FNV-1a 32-bit hashes (0 = none or species default for required layers).
struct CharacterLook
{
    u32 species = 0;
    u32 skinColor = 0xEAC09EFFu;
    u32 hairColor = 0x6B4326FFu;
    u32 eyeColor = 0x3E78B8FFu;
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

    // Unified modular body & wearable outfit selection.
    u32 bodyType = 0;
    u32 primaryColor = 0x4E78ADFFu;
    u32 secondaryColor = 0x685040FFu;
    u32 headgear = 0;
    u32 top = 0;
    u32 hands = 0;
    u32 waist = 0;
    u32 legs = 0;
    u32 feet = 0;
    u32 back = 0;
    u32 mainHand = 0;
    u32 offHand = 0;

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
    std::vector<u32> primaryColors;
    std::vector<u32> secondaryColors;

    std::vector<WeightedLayerId> bodyTypes;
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

    std::vector<WeightedLayerId> headgear;
    std::vector<WeightedLayerId> top;
    std::vector<WeightedLayerId> hands;
    std::vector<WeightedLayerId> waist;
    std::vector<WeightedLayerId> legs;
    std::vector<WeightedLayerId> feet;
    std::vector<WeightedLayerId> back;
    std::vector<WeightedLayerId> mainHand;
    std::vector<WeightedLayerId> offHand;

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

// One resolved 3D wearable/hair model to attach onto an entity's body this frame.
// A slot color of 0 preserves the wearable `.bqmodel`'s own default slot color.
struct ResolvedWearable
{
    std::string modelId;
    std::string socket;
    u32 skinColor = 0;
    u32 primaryColor = 0;
    u32 accentColor = 0;
    u32 materialColor = 0;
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

    // Resolve which base body `.bqmodel` id (e.g. `"humanoid"`, `"humanoid_female"`, `"ork_heavy"`) a look selects.
    std::string resolveBodyModel(const CharacterLook& look, std::string_view fallbackModel) const;
    const BodyTypeDef* resolveBodyType(const CharacterLook& look) const;

    // Resolve active 3D hair, accessories, outfit parts, and props for `look`, automatically
    // suppressing visual slots overridden by `equippedGearMask` (kEquipBit*).
    void resolveWearables(const CharacterLook& look, u32 equippedGearMask, std::vector<ResolvedWearable>& out) const;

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
