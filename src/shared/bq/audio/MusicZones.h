#pragma once
// Which music zone the player is in. Pure logic (no audio): the AudioEngine asks it each frame
// and crossfades when the answer changes.
//
// A zone is entered when the player is inside its shape and left once they are more than its
// exitMargin outside it (so standing on the edge doesn't flicker the music). Of the zones the
// player is in, the highest priority wins; on a tie, the one entered last.
#include "bq/audio/AudioDefs.h"

#include <span>

namespace bq::audio
{

// A placed stamp's footprint (world x/z, max exclusive), for stamp zones.
struct StampArea
{
    std::string_view stamp;
    float minX = 0, minZ = 0, maxX = 0, maxZ = 0;
};

struct ZoneContext
{
    glm::vec3 position{0.0f};
    bool inDungeon = false;
    std::string_view dungeonId;
    std::span<const StampArea> stamps; // placed stamps near the player (overworld)
};

// Distance (metres) from `pos` to the zone's shape: <= 0 inside. Everywhere is always -1; a
// stamp zone takes the nearest placement of its stamp (a large value when there is none).
float zoneDistance(const MusicZoneDef& z, const ZoneContext& ctx);
bool zoneRealmMatches(const MusicZoneDef& z, const ZoneContext& ctx);

class MusicZoneTracker
{
public:
    void setZones(const std::vector<MusicZoneDef>* zones); // resets who is inside
    // Updates who is inside; returns the winning zone's index into the zone list, or -1.
    int update(const ZoneContext& ctx);
    int current() const { return m_current; }
    bool inside(size_t zone) const { return zone < m_inside.size() && m_inside[zone] != 0; }

private:
    const std::vector<MusicZoneDef>* m_zones = nullptr;
    std::vector<u64> m_inside; // 0 = outside, else the order it was entered in
    u64 m_serial = 0;
    int m_current = -1;
};

} // namespace bq::audio
