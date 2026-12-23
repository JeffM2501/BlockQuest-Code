# Audio

Sound effects, streamed music and music zones. Code: `src/shared/bq/audio/` (no SDL, unit-tested
in `test_audio.cpp`) and `src/client/audio/AudioDevice` + `src/client/ClientAudio.cpp` (the SDL
output and the game hooks). Audio is client presentation only: the server never loads it and it
is outside the content hash, so changing a sound never stops a client connecting.

## How it fits together

| Piece | Where | Does |
|---|---|---|
| `AudioDecoder` | `bq/audio/AudioDecoder` | reads a file a piece at a time into float frames (WAV, Ogg Vorbis) |
| `Mixer` | `bq/audio/Mixer` | voices, buses, fades, distance falloff and panning, resampling to 48 kHz stereo |
| `AudioEngine` | `bq/audio/AudioEngine` | the sound manager: loads definitions, decodes and caches sounds, plays events, streams music, picks zone music |
| `MusicZoneTracker` | `bq/audio/MusicZones` | which zone the player is in (pure logic) |
| `AudioDevice` | `client/audio/AudioDevice` | an SDL3 playback stream whose callback calls `AudioEngine::mix` |

Threads: the game thread posts events, moves the listener and picks music; SDL's audio thread
calls `mix()`; the engine's streaming thread decodes music ahead (2 s per track) into a ring
buffer each music voice reads from. The mixer's voice list has one mutex, held briefly by both
sides.

## Files

```
assets/audio/
  events/*.json   sound events
  zones/*.json    music zones
  sfx/*.wav|ogg   short sounds: decoded into memory when the definitions load
  music/*.ogg|wav music: decoded a piece at a time while it plays
```

Paths inside the JSON are relative to `assets/audio/`. **Formats** (by extension), any rate from
4 to 192 kHz (the mixer resamples):

| Format | Read by | Notes |
|---|---|---|
| `.wav` | `openWav` | PCM 8/16/24/32-bit or 32-bit float, mono or stereo. Streamed from disk |
| `.ogg` | `openVorbis` (stb_vorbis) | Ogg Vorbis, any channel count (more than two are mixed down to stereo). The compressed file is read into memory (about 1 MB a minute of music) and decoded a piece at a time on the streaming thread |

Use Ogg for music (about a tenth of the size) and either for sound effects (they're decoded whole
when the definitions load, so the format only changes the file size). Keep sound effects mono
(they are panned in the world) and short; music can be stereo.

In Dev builds the client watches `assets/audio`: saving a JSON or WAV reloads everything (a track
that is still wanted keeps playing). The F3 Debug window's **Audio** section shows the voices,
the zone and track, volume sliders per bus, every zone (with `[inside]`), and a Play button per
event.

## Sound events

The game never names a file: it posts an **event** ("ui.click", "anim.footstep") and the event's
definition says what plays. An event nobody defined is silently ignored, so the code can post
events before anyone has made the sound.

```json
{
  "events": {
    "anim.footstep": {
      "sounds": ["sfx/footstep_1.wav", "sfx/footstep_2.wav"],
      "volume": [0.25, 0.35], "pitch": [0.9, 1.1],
      "spatial": true, "minDistance": 2, "maxDistance": 24, "maxInstances": 12
    }
  }
}
```

| Field | Default | Meaning |
|---|---|---|
| `sound` / `sounds` | required | one file, or several: one is picked at random each time, never the same one twice in a row |
| `volume` | 1 | a number, or `[min, max]` for a random volume per play |
| `pitch` | 1 | playback rate (1.5 = a fifth up, and shorter); a number or `[min, max]` |
| `bus` | `sfx` | `sfx`, `ui`, `ambient` or `music`: the volume slider it follows |
| `spatial` | false | placed in the world: quieter with distance, panned left / right |
| `minDistance`, `maxDistance` | 2, 32 | full volume inside `minDistance`, silent at `maxDistance` (and not started at all beyond it) |
| `loop` | false | loops until stopped (from code) |
| `maxInstances` | 0 | at most this many playing at once (0 = no limit); extra plays are dropped |
| `cooldown` | 0 | seconds before the event can play again |

Event ids must be unique across all files. When all 64 voices are busy the quietest sound effect
is cut for the new one; music is never cut.

### Events the game posts

| Event | When | Where |
|---|---|---|
| `ui.click` | a click activates anything clickable in the game UI (buttons, checkboxes, rows) | 2D |
| `ui.error` | an error toast ("Can't do that now") | 2D |
| `ui.notify` | a party invite | 2D |
| `chat.whisper` | someone whispers you | 2D |
| `combat.hit`, `combat.crit` | your hit lands (on someone else) | 2D |
| `combat.hurt` | you are hit | 2D |
| `combat.block`, `combat.miss`, `combat.heal` | a block, a dodge / immune / absorb, a heal (in your fight) | 2D |
| `gather.done` | gathering finished | 2D |
| `player.levelup` | your level went up | 2D |
| `realm.enter` | you went through a portal (into or out of a dungeon) | 2D |
| `anim.<event>` | a clip event: `anim.footstep`, `anim.hit` (the swing's contact), `anim.cast_release` | at the entity |
| `<tag>` | a clip's `sfx:<tag>` event (the death clip's `body_fall`) | at the entity |
| `vfx.<tag>` | a clip's `vfx:<tag>` event (the boss slam's `vfx.ground_slam`) | at the entity |

Particle effects use the same names where they overlap: `combat.hit`, `player.levelup` and
`vfx.<tag>`. One moment can have a sound and an effect, each defined in its own folder
([VFX.md](VFX.md#effect-names-bindings)).

Clip events come from every animated model in view (players, creatures, NPCs), so an animator adds
a sound to a clip by adding an `sfx:<id>` event in the Animation Editor and defining `<id>` here.
An avatar seen for the first time doesn't fire the events it is in the middle of.

From C++: `sfx("my.event")` (2D) or `sfx("my.event", position)` in `ClientApp`, or
`AudioEngine::post` directly.

## Music zones

A zone is an area that plays a track while the player is in it. Of the zones the player is in, the
**highest priority** plays (on a tie, the one entered last). Changing zone crossfades: the old
track fades out over **its** zone's `fadeOut` while the new one fades in over **its** `fadeIn`;
leaving every zone fades the music out to silence. Two zones with the same track don't restart it
(only the volume changes), and coming back to a track that is still fading out brings it back from
where it was.

```json
{
  "zones": [
    { "id": "outpost", "music": "music/town.ogg", "stamp": "outpost", "padding": 24,
      "priority": 10, "volume": 0.8, "fadeIn": 3, "fadeOut": 5 },
    { "id": "crypt", "music": "music/crypt.ogg", "everywhere": true, "realm": "dungeon:crypt",
      "priority": 10 }
  ]
}
```

| Field | Default | Meaning |
|---|---|---|
| `id` | required | unique name (the debug window, logs) |
| `music` | required | the track; `""` = silence (a high-priority zone that hushes the ones under it) |
| `priority` | 0 | higher wins |
| `volume` | 1 | the track's volume in this zone (under the music slider) |
| `fadeIn`, `fadeOut` | 2, 3 | seconds |
| `loop` | true | the track loops; false plays it once (then silence until the zone changes) |
| `exitMargin` | 4 | metres past the edge before the zone counts as left (no flicker on the edge) |
| `realm` | `overworld` | `overworld`, `dungeon` (any dungeon), `dungeon:<id>`, or `any` |

Exactly one shape:

| Shape | Covers |
|---|---|
| `"everywhere": true` | the whole realm (dungeon music, or low-priority overworld music) |
| `"stamp": "<id>"`, `"padding": m` | every placement of that POI stamp, its footprint grown by `padding` metres (height ignored). Overworld only. A town is a stamp, so its music follows it wherever world generation puts it |
| `"circle": { "center": [x, z], "radius": r }` | a column of the world (height ignored) |
| `"sphere": { "center": [x, y, z], "radius": r }` | a ball |
| `"box": { "min": [x, y, z], "max": [x, y, z] }` | a box |

The client lists the POIs within 384 m of the player (again after every 48 m) for stamp zones.

## Volume and flags

Buses: `music` (default 0.7), `sfx`, `ui`, `ambient` (1.0), all under the master volume. The player
sets the master, the music and the effects (the other three buses together) in the Settings window,
and they are saved ([SETTINGS.md](SETTINGS.md)). Client flags, for one run: `--no-audio`, `--no-music` (zones off), `--volume`, `--music-volume`, `--sfx-volume`,
`--ui-volume`, `--ambient-volume` (each 0..1). Benchmarks (`--bench`) run without audio.

## Placeholder content

The sounds (WAV) and the three music loops (Ogg Vorbis, about 230 KB together) in `assets/audio`
are synthesized by `scripts/make_placeholder_audio.py` (no samples). Writing Ogg needs the
`soundfile` package; the script's docstring sets it up in a venv under `cache/tools/`. Replace any file with a real
one of the same name; running the script again overwrites the WAVs it made and never the JSON.

## Testing

`test_audio.cpp`: WAV decoding (formats, streaming, rewind, bad files), Ogg Vorbis decoding (a
small valid Ogg Vorbis file built in the test, as there's no encoder in the build: headers, length,
streaming, rewind, mono and stereo, bad files, an Ogg zone track streaming in the engine), the mixer (resampling,
buses, fades, falloff and panning, voice stealing, stream underruns), the definitions' parser and
its errors, the zone tracker (priority, ties, hysteresis, realms, stamps), the engine end to end
(events, cooldowns, instance limits, crossfades between zones, reclaiming a fading track) mixing
offline, and that every shipped definition loads and every file it names decodes.
