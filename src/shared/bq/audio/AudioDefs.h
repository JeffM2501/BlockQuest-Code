#pragma once
// Audio content (client presentation only: outside the content hash, like the UI):
//
//   assets:/audio/events/*.json   sound events: a name the game posts ("ui.click", "anim.footstep")
//                                 -> one of several sound files, volume, pitch, bus, 3D falloff
//   assets:/audio/zones/*.json    music zones: areas of the world that play a music track while
//                                 the player is inside; the highest priority zone wins
//
// Sound and music paths are relative to assets:/audio/. See docs/AUDIO.md for the schema.
#include "bq/audio/Mixer.h"
#include "bq/vfs/Vfs.h"

#include <glm/vec3.hpp>

#include <map>
#include <string>
#include <vector>

namespace bq::audio
{

struct SoundEventDef
{
    std::string id;
    std::vector<std::string> sounds; // virtual paths (assets:/audio/...), one picked per play
    float volumeMin = 1.0f, volumeMax = 1.0f;
    float pitchMin = 1.0f, pitchMax = 1.0f;
    Bus bus = Bus::Sfx;
    bool spatial = false;
    float minDistance = 2.0f, maxDistance = 32.0f;
    bool loop = false;
    u32 maxInstances = 0;  // 0 = no limit
    float cooldown = 0.0f; // seconds between plays
};

enum class ZoneShape : u8 { Everywhere, Sphere, Circle, Box, Stamp };
enum class ZoneRealm : u8 { Overworld, Dungeon, Any };

struct MusicZoneDef
{
    std::string id;
    std::string music;     // virtual path; empty = silence (a zone that hushes lower ones)
    int priority = 0;
    float volume = 1.0f;
    float fadeIn = 2.0f, fadeOut = 3.0f;
    bool loop = true;
    ZoneShape shape = ZoneShape::Everywhere;
    glm::vec3 center{0.0f}; // sphere (x, y, z), circle (x, -, z)
    float radius = 0.0f;
    glm::vec3 boxMin{0.0f}, boxMax{0.0f};
    std::string stamp;      // stamp id: the zone covers every placement of it
    float padding = 0.0f;   // stamp: metres added around the footprint
    float exitMargin = 4.0f; // metres past the edge before the zone counts as left
    ZoneRealm realm = ZoneRealm::Overworld;
    std::string dungeon;    // realm Dungeon: only this dungeon id (empty = any dungeon)
};

struct AudioDefs
{
    std::map<std::string, SoundEventDef, std::less<>> events;
    std::vector<MusicZoneDef> zones;
    const SoundEventDef* event(std::string_view id) const;
};

// Parse one events file / zones file into `out`. Errors name the file and the entry.
bool parseSoundEvents(std::string_view json, std::string_view file, AudioDefs& out, std::vector<std::string>& errors);
bool parseMusicZones(std::string_view json, std::string_view file, AudioDefs& out, std::vector<std::string>& errors);
// Everything under assets:/audio/events and assets:/audio/zones. Bad files are reported in
// `errors` and skipped; the rest still load.
AudioDefs loadAudioDefs(const vfs::Vfs& vfs, std::vector<std::string>& errors);
// Every sound and music file the definitions name that doesn't exist or doesn't decode.
std::vector<std::string> checkAudioFiles(const vfs::Vfs& vfs, const AudioDefs& defs);

} // namespace bq::audio
