#pragma once
// The day and night cycle (game.json "day"; docs/TOWNS.md, "Day and night"). The server owns the
// clock and sends the hour to clients (WorldTime); clients light the world from it and farm
// workers keep its hours. Hours run 0..24: the sun rises at 6, is highest at 12 and sets at 18.
#include <algorithm>
#include <cmath>

namespace bq
{

struct DayClock
{
    double minutes = 24.0;  // real minutes in one game day (0 = the clock stands still)
    double startHour = 8.0; // the hour when the server starts

    // Hours per real second.
    double rate() const { return minutes > 0.0 ? 24.0 / (minutes * 60.0) : 0.0; }
    // The hour `seconds` after the clock showed `fromHour`.
    double advance(double fromHour, double seconds) const { return wrap(fromHour + seconds * rate()); }
    static double wrap(double hour)
    {
        const double h = std::fmod(hour, 24.0);
        return h < 0.0 ? h + 24.0 : h;
    }
};

// Sun elevation in radians: 0 at 6 and 18, up to `peak` at noon, down to -peak at midnight.
inline float sunElevationAt(double hour, float peak = 1.2f)
{
    constexpr double kTau = 6.283185307179586;
    return static_cast<float>(std::sin((hour - 6.0) / 24.0 * kTau)) * peak;
}

// Sun azimuth in radians: rises in the east, sets in the west (a quarter turn either side of noon).
inline float sunAzimuthAt(double hour)
{
    constexpr double kPi = 3.141592653589793;
    return static_cast<float>(std::clamp((hour - 12.0) / 12.0, -1.0, 1.0) * kPi * 0.5) + 0.6f;
}

// True between `start` and `end` (hours; start < end).
inline bool withinHours(double hour, double start, double end) { return hour >= start && hour < end; }
// Stage 11: true from `from` until `to` (hours), going past midnight when `to` is earlier.
inline bool inHours(double hour, double from, double to) { return from <= to ? hour >= from && hour < to : hour >= from || hour < to; }

} // namespace bq
