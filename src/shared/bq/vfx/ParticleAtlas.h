#pragma once
// The particle sprite atlas: every PNG under assets:/textures/particles/ packed into one RGBA8
// texture (GPU-free so it is tested; the client uploads it). Sprites are any size up to 256 px;
// flipbooks are frames side by side in one file. Sprites are usually white with an alpha shape:
// the emitter's colour tints them. See docs/VFX.md.
#include "bq/core/Types.h"

#include <glm/vec4.hpp>

#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace bq::vfs
{
class Vfs;
}

namespace bq::vfx
{

struct SpriteImage
{
    std::string name;
    i32 width = 0, height = 0;
    std::vector<u8> rgba;
};

struct ParticleAtlas
{
    i32 size = 0;          // width = height, power of two
    std::vector<u8> rgba;  // size * size * 4
    std::unordered_map<std::string, glm::vec4> rects; // name -> (u0, v0, u1, v1)
    std::vector<std::string> warnings;
};

inline constexpr i32 kMaxSpriteSize = 256;
inline constexpr i32 kSpritePadding = 2; // edge pixels repeated around each sprite (no bleeding)

// Shelf packing, tallest first. nullopt + error if the sprites don't fit in maxSize.
std::optional<ParticleAtlas> packParticleAtlas(std::vector<SpriteImage> sprites, i32 maxSize, std::string* error = nullptr);
// Every assets:/textures/particles/*.png. Undecodable or oversized files are skipped with a warning.
std::optional<ParticleAtlas> buildParticleAtlas(const vfs::Vfs& vfs, i32 maxSize, std::string* error = nullptr);

} // namespace bq::vfx
