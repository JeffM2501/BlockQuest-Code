#pragma once
#include <chrono>

namespace bq
{
using Clock = std::chrono::steady_clock;
using Seconds = std::chrono::duration<double>;

inline double secondsSince(Clock::time_point start)
{
    return Seconds(Clock::now() - start).count();
}
} // namespace bq
