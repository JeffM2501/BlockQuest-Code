#pragma once
// Stage 7: item icons drawn from models on the CPU (no GPU or window), for the UI atlas: a
// three-quarter view, flat shaded, framed by what is drawn, with a dark outline. Slots use the
// icon when there is one and the RPG Awesome glyph otherwise (docs/GAME_UI.md).
#include "bq/model/Model.h"
#include "bq/model/ModelDraw.h"

#include <array>
#include <span>
#include <string_view>
#include <vector>

namespace bq::model
{

// A square RGBA image (straight alpha) that replaces the texture of one face of one node, as
// FaceOverride does for the GPU: sampled with the face's own UVs, unrotated, on a white base. The
// character looks (AppearanceCatalog) composite these.
struct IconFaceImage
{
    std::string_view node;
    u8 face = 5;              // 0..5 (+X -X +Y -Y +Z -Z)
    const u8* rgba = nullptr; // size x size x 4
    i32 size = 0;
};

struct IconPart
{
    const Model* model = nullptr;
    glm::mat4 world{1.0f};
    std::array<u32, kMaterialSlotCount> slotColors{};
    std::span<const IconFaceImage> faceImages; // optional per-face images
    std::span<const u8> only;                  // optional: draw node i only when only[i] != 0
    std::span<const glm::mat4> matrices;       // optional pre-evaluated node matrices (e.g. evaluateBound)
};

enum class IconView : u8
{
    Object,  // three-quarter view from the front right, above
    Weapon,  // right hand: from the +X side, leaning so the grip's +Y runs to the upper right
    Offhand, // left hand (shields, bows): upright, from the -X side where their faces point
    Portrait, // a face: from the front (-Z), a little to its right and above
};

// `size` x `size` RGBA, straight alpha, transparent where nothing is drawn. Empty when nothing
// is drawn. When `atlas` is given, textured faces sample the model atlas like model.frag.hlsl.
std::vector<u8> renderModelIcon(std::span<const IconPart> parts, i32 size, IconView view = IconView::Object,
    const ModelAtlas* atlas = nullptr);

} // namespace bq::model
