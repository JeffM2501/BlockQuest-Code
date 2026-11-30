#include "bq/worldgen/Noise.h"

#include <cmath>

namespace bq::gen {

namespace {

// 8 unit gradients at 22.5 + 45k degrees. Axis-aligned gradients make ridged noise draw straight
// creases along lattice lines; offsetting the directions removes those seams.
constexpr float kC = 0.92387953f, kSn = 0.38268343f;
constexpr float kGrad2[8][2] = {{kC, kSn}, {kSn, kC}, {-kSn, kC}, {-kC, kSn}, {-kC, -kSn}, {-kSn, -kC}, {kSn, -kC}, {kC, -kSn}};
constexpr float kGrad3[12][3] = {{1, 1, 0}, {-1, 1, 0}, {1, -1, 0}, {-1, -1, 0}, {1, 0, 1}, {-1, 0, 1},
                                 {1, 0, -1}, {-1, 0, -1}, {0, 1, 1}, {0, -1, 1}, {0, 1, -1}, {0, -1, -1}};

inline float fade(float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }

inline float dot2(u64 seed, i32 ix, i32 iz, float dx, float dz) {
    const auto& g = kGrad2[hashCoords(seed, ix, iz) & 7u];
    return g[0] * dx + g[1] * dz;
}

inline float dot3(u64 seed, i32 ix, i32 iy, i32 iz, float dx, float dy, float dz) {
    const auto& g = kGrad3[(hashCoords(seed, ix, iy, iz) >> 8) % 12u];
    return g[0] * dx + g[1] * dy + g[2] * dz;
}

} // namespace

float gradient2(u64 seed, float x, float z) {
    const float fx0 = std::floor(x), fz0 = std::floor(z);
    const i32 ix = static_cast<i32>(fx0), iz = static_cast<i32>(fz0);
    const float dx = x - fx0, dz = z - fz0;
    const float n00 = dot2(seed, ix, iz, dx, dz);
    const float n10 = dot2(seed, ix + 1, iz, dx - 1.0f, dz);
    const float n01 = dot2(seed, ix, iz + 1, dx, dz - 1.0f);
    const float n11 = dot2(seed, ix + 1, iz + 1, dx - 1.0f, dz - 1.0f);
    const float u = fade(dx), v = fade(dz);
    return lerp(lerp(n00, n10, u), lerp(n01, n11, u), v) * 1.4142135f;
}

float gradient3(u64 seed, float x, float y, float z) {
    const float fx0 = std::floor(x), fy0 = std::floor(y), fz0 = std::floor(z);
    const i32 ix = static_cast<i32>(fx0), iy = static_cast<i32>(fy0), iz = static_cast<i32>(fz0);
    const float dx = x - fx0, dy = y - fy0, dz = z - fz0;
    const float u = fade(dx), v = fade(dy), w = fade(dz);
    const float x00 = lerp(dot3(seed, ix, iy, iz, dx, dy, dz), dot3(seed, ix + 1, iy, iz, dx - 1, dy, dz), u);
    const float x10 = lerp(dot3(seed, ix, iy + 1, iz, dx, dy - 1, dz), dot3(seed, ix + 1, iy + 1, iz, dx - 1, dy - 1, dz), u);
    const float x01 = lerp(dot3(seed, ix, iy, iz + 1, dx, dy, dz - 1), dot3(seed, ix + 1, iy, iz + 1, dx - 1, dy, dz - 1), u);
    const float x11 =
        lerp(dot3(seed, ix, iy + 1, iz + 1, dx, dy - 1, dz - 1), dot3(seed, ix + 1, iy + 1, iz + 1, dx - 1, dy - 1, dz - 1), u);
    return lerp(lerp(x00, x10, v), lerp(x01, x11, v), w);
}

float fbm2(u64 seed, float x, float z, int octaves, float gain, float lacunarity) {
    float sum = 0.0f, amp = 1.0f, norm = 0.0f, freq = 1.0f;
    for (int i = 0; i < octaves; ++i) {
        sum += gradient2(seed + static_cast<u64>(i) * 0x51ED27ull, x * freq, z * freq) * amp;
        norm += amp;
        amp *= gain;
        freq *= lacunarity;
    }
    return sum / norm;
}

float ridged2(u64 seed, float x, float z, int octaves) {
    float sum = 0.0f, amp = 1.0f, norm = 0.0f, freq = 1.0f, weight = 1.0f;
    for (int i = 0; i < octaves; ++i) {
        float n = gradient2(seed + static_cast<u64>(i) * 0x9E37ull, x * freq, z * freq);
        n = 1.0f - (n < 0.0f ? -n : n);
        n *= n;
        n *= weight;
        weight = n * 1.5f;
        if (weight > 1.0f) weight = 1.0f;
        sum += n * amp;
        norm += amp;
        amp *= 0.5f;
        freq *= 2.0f;
    }
    return sum / norm;
}

} // namespace bq::gen
