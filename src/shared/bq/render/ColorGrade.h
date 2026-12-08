#pragma once
// Final colour grade (docs/RENDERING_GRADE.md): the scene is drawn in linear light into an HDR
// target, then one full-screen pass grades it, applies the tone curve and gamma, and writes the
// window. The settings come from assets:/render/grading.json (client-only; not in the content
// hash, so tuning it never locks a client out of a server). GPU-free so it is unit-tested.
#include "bq/core/Types.h"

#include <glm/vec3.hpp>

#include <string>

namespace bq
{

enum class ToneCurve : u8
{
    Aces,    // ACES fitted: punchy, rolls bright colours off towards white
    Neutral, // Khronos PBR Neutral: keeps hue and saturation in the highlights
};

struct ColorGrade
{
    // In linear light, before the tone curve:
    float exposure = 0.0f;          // stops (+1 = twice as bright)
    glm::vec3 whiteBalance{1.0f};   // per-channel multiplier
    float contrast = 1.0f;          // around mid grey (0.18); > 1 deepens shadows and lifts highlights
    float saturation = 1.0f;        // 0 = grey, 1 = unchanged
    ToneCurve curve = ToneCurve::Aces;
    // On the display range (0..1), after the curve:
    glm::vec3 lift{0.0f};           // raises (or with < 0 crushes) the shadows, per channel
    float gamma = 1.0f;             // midtones: > 1 brightens, < 1 darkens
    glm::vec3 gain{1.0f};           // scales the highlights, per channel
    float vignette = 0.0f;          // 0..1: how much the corners darken
};

// Parses grading.json. Every key is optional (missing = the default above); unknown keys and
// out-of-range values are errors, so a typo never silently does nothing. On error `out` is
// unchanged.
bool parseColorGrade(const std::string& json, ColorGrade& out, std::string& err);

} // namespace bq
