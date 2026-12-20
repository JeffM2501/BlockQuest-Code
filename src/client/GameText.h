#pragma once
// Text helpers shared by the ImGui prototype screens and the Stage 6B game UI.
#include "bq/core/Types.h"
#include "bq/items/ActionBar.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <string>

namespace bq::client
{

inline const char* const kBarKeys[kActionBarSlots] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "-", "="};

inline std::string statLabel(const std::string& key)
{
    if (key == "dot_resist") return "DoT resist"; // shortens bleeds, poisons and burns
    std::string s = key;
    std::replace(s.begin(), s.end(), '_', ' ');
    if (!s.empty()) s[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));
    return s;
}

inline std::string formatStat(double v)
{
    char buf[32];
    if (std::abs(v - std::round(v)) < 1e-4) std::snprintf(buf, sizeof buf, "%.0f", v);
    else std::snprintf(buf, sizeof buf, "%.2f", v);
    return buf;
}

} // namespace bq::client
