#pragma once
#include "bq/core/Types.h"

#include <chrono>
#include <format>
#include <string>

namespace bq
{
// "2026-12-22 21:05 UTC" from unix seconds. Field by field: GCC 13 can't format a time_point.
inline std::string utcText(i64 unixSeconds)
{
    const std::chrono::sys_seconds t{std::chrono::seconds{unixSeconds}};
    const auto day = std::chrono::floor<std::chrono::days>(t);
    const std::chrono::year_month_day d{day};
    const std::chrono::hh_mm_ss time{t - day};
    return std::format("{:04}-{:02}-{:02} {:02}:{:02} UTC", static_cast<int>(d.year()), static_cast<unsigned>(d.month()), static_cast<unsigned>(d.day()),
        time.hours().count(), time.minutes().count());
}
// Now, for a file name: "20261227_210512". Names sort by time.
inline std::string fileStamp()
{
    const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
    const auto day = std::chrono::floor<std::chrono::days>(now);
    const std::chrono::year_month_day d{day};
    const std::chrono::hh_mm_ss time{now - day};
    return std::format("{:04}{:02}{:02}_{:02}{:02}{:02}", static_cast<int>(d.year()), static_cast<unsigned>(d.month()), static_cast<unsigned>(d.day()),
        time.hours().count(), time.minutes().count(), time.seconds().count());
}
} // namespace bq
