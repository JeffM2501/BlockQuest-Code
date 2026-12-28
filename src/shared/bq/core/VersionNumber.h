#pragma once
// Version numbers like "0.17.0", read and compared (docs/UPDATES.md). The game's own is BQ_VERSION (Version.h).
#include "bq/core/Types.h"

#include <array>
#include <charconv>
#include <optional>
#include <string_view>

namespace bq
{

using VersionNumber = std::array<u32, 3>;

// Exactly three numbers with dots between them, or nothing.
inline std::optional<VersionNumber> parseVersion(std::string_view text)
{
    VersionNumber v{};
    const char* at = text.data();
    const char* const end = at + text.size();
    for (size_t i = 0; i < v.size(); ++i)
    {
        if (i > 0 && (at == end || *at++ != '.')) return std::nullopt;
        const auto r = std::from_chars(at, end, v[i]);
        if (r.ec != std::errc{}) return std::nullopt;
        at = r.ptr;
    }
    return at == end ? std::optional(v) : std::nullopt;
}

// Whether `a` is a later version than `b`. False when either can't be read.
inline bool laterVersion(std::string_view a, std::string_view b)
{
    const auto x = parseVersion(a), y = parseVersion(b);
    return x && y && *x > *y;
}

} // namespace bq
