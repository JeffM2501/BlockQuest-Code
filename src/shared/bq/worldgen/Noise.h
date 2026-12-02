#pragma once
// Deterministic hashing and gradient noise for world generation.
//
// Determinism matters: client and server (and Windows/Linux builds) must generate bit-identical
// terrain from the same seed. So this uses only integer hashing and float + - * floor (no
// transcendentals, no std::random distributions), and Premake disables FMA contraction on
// GCC/Clang. Golden values in test_worldgen.cpp catch any drift. See ADR-0006.
#include "bq/core/Types.h"

namespace bq::gen
{

// SplitMix64 finaliser.
constexpr u64 mix64(u64 x)
{
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

constexpr u64 hashCoords(u64 seed, i32 a, i32 b = 0, i32 c = 0)
{
    u64 h = mix64(seed);
    h = mix64(h ^ static_cast<u64>(static_cast<u32>(a)));
    h = mix64(h ^ (static_cast<u64>(static_cast<u32>(b)) << 1));
    h = mix64(h ^ (static_cast<u64>(static_cast<u32>(c)) << 2));
    return h;
}

// Derive an independent seed for a named sub-generator.
constexpr u64 subSeed(u64 seed, u64 salt) { return mix64(seed ^ mix64(salt)); }

// [0, 1) from the top 24 bits (exactly representable in a float).
constexpr float hashToUnit(u64 h) { return static_cast<float>(h >> 40) * (1.0f / 16777216.0f); }

// Gradient (Perlin-style) noise, roughly in [-1, 1].
float gradient2(u64 seed, float x, float z);
float gradient3(u64 seed, float x, float y, float z);

// Fractal sum of gradient2 octaves, normalised to roughly [-1, 1].
float fbm2(u64 seed, float x, float z, int octaves, float gain = 0.5f, float lacunarity = 2.0f);

// Ridged multifractal in [0, 1]: sharp crests for mountains.
float ridged2(u64 seed, float x, float z, int octaves);

} // namespace bq::gen
