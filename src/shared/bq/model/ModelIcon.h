#pragma once
// Stage 7: item icons drawn from models on the CPU (no GPU or window), for the UI atlas: a
// three-quarter view, flat shaded, framed by what is drawn, with a dark outline. Slots use the
// icon when there is one and the RPG Awesome glyph otherwise (docs/GAME_UI.md).
#include "bq/model/Model.h"
#include "bq/model/ModelDraw.h"

#include <array>
#include <span>
#include <vector>

namespace bq::model
{

struct IconPart
{
    const Model* model = nullptr;
    glm::mat4 world{1.0f};
    std::array<u32, kMaterialSlotCount> slotColors{};
};

enum class IconView : u8
{
    Object,  // three-quarter view from the front right, above
    Weapon,  // right hand: from the +X side, leaning so the grip's +Y runs to the upper right
    Offhand, // left hand (shields, bows): upright, from the -X side where their faces point
};

// `size` x `size` RGBA, straight alpha, transparent where nothing is drawn. Empty when nothing
// is drawn. When `atlas` is given, textured faces sample the model atlas like model.frag.hlsl.
std::vector<u8> renderModelIcon(std::span<const IconPart> parts, i32 size, IconView view = IconView::Object,
    const ModelAtlas* atlas = nullptr);

} // namespace bq::model
