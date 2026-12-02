#pragma once
#include "bq/core/Types.h"

#include <span>
#include <string_view>

namespace bq
{

// 64-bit FNV-1a. Stable across platforms; used for content hashes and string IDs.
constexpr u64 fnv1a64(std::span<const u8> data, u64 seed = 0xcbf29ce484222325ull)
{
    u64 h = seed;
    for (u8 b : data)
    {
        h ^= b;
        h *= 0x100000001b3ull;
    }
    return h;
}

constexpr u64 fnv1a64(std::string_view s, u64 seed = 0xcbf29ce484222325ull)
{
    u64 h = seed;
    for (char c : s)
    {
        h ^= static_cast<u8>(c);
        h *= 0x100000001b3ull;
    }
    return h;
}

} // namespace bq
