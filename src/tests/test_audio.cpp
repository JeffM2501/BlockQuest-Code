#include <doctest.h>

#include "bq/audio/AudioEngine.h"
#include "bq/vfs/LooseFileSource.h"
#include "bq/vfs/MemoryFileSource.h"
#include "bq/vfs/AssetSystem.h"

#include <cmath>
#include <cstring>
#include <filesystem>

using namespace bq;
using namespace bq::audio;

namespace
{

SoundBuffer sine(u32 rate, u16 channels, float seconds, float freq = 440.0f, float amp = 0.5f)
{
    SoundBuffer s;
    s.sampleRate = rate;
    s.channels = channels;
    const auto frames = static_cast<size_t>(rate * seconds);
    for (size_t i = 0; i < frames; ++i)
        for (u16 c = 0; c < channels; ++c) s.samples.push_back(amp * std::sin(6.2831853f * freq * static_cast<float>(i) / static_cast<float>(rate)));
    return s;
}

SoundBuffer constant(u32 rate, float seconds, float value)
{
    SoundBuffer s;
    s.sampleRate = rate;
    s.channels = 1;
    s.samples.assign(static_cast<size_t>(rate * seconds), value);
    return s;
}

float maxAbs(const std::vector<float>& v)
{
    float m = 0.0f;
    for (float x : v) m = std::max(m, std::abs(x));
    return m;
}

vfs::Bytes makeSilentVorbis(u16 channels, u32 rate, u32 packets);

std::unique_ptr<vfs::MemoryFileSource> audioFiles()
{
    auto mem = std::make_unique<vfs::MemoryFileSource>("audio test");
    mem->add("audio/sfx/beep.wav", encodeWav16(sine(22050, 1, 0.25f)));
    mem->add("audio/music/a.wav", encodeWav16(constant(22050, 3.0f, 0.5f)));
    mem->add("audio/music/b.wav", encodeWav16(constant(22050, 3.0f, 0.25f)));
    mem->add("audio/music/quiet.ogg", makeSilentVorbis(2, 22050, 400));
    mem->addText("audio/events/test.json", R"({ "events": {
        "beep": { "sound": "sfx/beep.wav", "volume": 0.5 },
        "step": { "sounds": ["sfx/beep.wav", "sfx/beep.wav"], "spatial": true, "minDistance": 1, "maxDistance": 10, "maxInstances": 2 },
        "slow": { "sound": "sfx/beep.wav", "cooldown": 1.0 } } })");
    mem->addText("audio/zones/test.json", R"({ "zones": [
        { "id": "town", "music": "music/a.wav", "circle": { "center": [0, 0], "radius": 10 }, "priority": 5, "fadeIn": 0.5, "fadeOut": 0.5 },
        { "id": "square", "music": "music/b.wav", "circle": { "center": [0, 0], "radius": 3 }, "priority": 9, "fadeIn": 0.5, "fadeOut": 0.5 },
        { "id": "crypt", "music": "music/b.wav", "everywhere": true, "realm": "dungeon:crypt", "priority": 1 },
        { "id": "ogg", "music": "music/quiet.ogg", "everywhere": true, "realm": "dungeon:ogg", "priority": 1 } ] })");
    return mem;
}

// A minimal, valid Ogg Vorbis file built by hand (there's no encoder in the build): real Ogg
// pages with CRCs, the three Vorbis headers with a one-entry setup (one codebook, floor 1,
// residue 0, one mapping, one short-block mode), and `packets` audio packets whose floors are all
// "unused", so they decode to silence. Each packet after the first gives blocksize/2 = 128 frames.
vfs::Bytes makeSilentVorbis(u16 channels, u32 rate, u32 packets)
{
    struct Bits
    {
        std::vector<u8> bytes;
        u32 bit = 0;
        void put(u32 value, u32 count)
        {
            for (u32 i = 0; i < count; ++i, ++bit)
            {
                if (bit % 8 == 0) bytes.push_back(0);
                if ((value >> i) & 1u) bytes.back() |= static_cast<u8>(1u << (bit % 8));
            }
        }
    };
    const auto le = [](std::vector<u8>& v, u64 x, int n)
    { for (int i = 0; i < n; ++i) v.push_back(static_cast<u8>(x >> (8 * i))); };
    const auto header = [](u8 type)
    { std::vector<u8> v{type}; for (char c : std::string_view("vorbis")) v.push_back(static_cast<u8>(c)); return v; };

    std::vector<u8> ident = header(1);
    le(ident, 0, 4);
    ident.push_back(static_cast<u8>(channels));
    le(ident, rate, 4);
    le(ident, 0, 12);
    ident.push_back(0xB8); // blocksizes 2^8 / 2^11
    ident.push_back(1);

    std::vector<u8> comment = header(3);
    le(comment, 2, 4);
    comment.push_back('b');
    comment.push_back('q');
    le(comment, 0, 4);
    comment.push_back(1);

    Bits b;
    b.put(0, 8);                       // 1 codebook
    b.put(0x564342, 24);
    b.put(1, 16);                      // dimensions
    b.put(2, 24);                      // entries
    b.put(0, 1);                       // not ordered
    b.put(0, 1);                       // not sparse
    b.put(0, 5);                       // lengths 1, 1
    b.put(0, 5);
    b.put(0, 4);                       // no lookup
    b.put(0, 6);                       // 1 time-domain transform
    b.put(0, 16);
    b.put(0, 6);                       // 1 floor
    b.put(1, 16);                      // floor 1
    b.put(0, 5);                       // no partitions
    b.put(0, 2);                       // multiplier 1
    b.put(8, 4);                       // range bits
    b.put(0, 6);                       // 1 residue
    b.put(0, 16);                      // type 0
    b.put(0, 24);                      // begin
    b.put(0, 24);                      // end
    b.put(0, 24);                      // partition size 1
    b.put(0, 6);                       // 1 classification
    b.put(0, 8);                       // classbook 0
    b.put(0, 3);                       // cascade
    b.put(0, 1);
    b.put(0, 6);                       // 1 mapping
    b.put(0, 16);
    b.put(0, 1);                       // 1 submap
    b.put(0, 1);                       // no coupling
    b.put(0, 2);
    b.put(0, 8);                       // submap: time
    b.put(0, 8);                       //         floor 0
    b.put(0, 8);                       //         residue 0
    b.put(0, 6);                       // 1 mode
    b.put(0, 1);                       // short block
    b.put(0, 16);
    b.put(0, 16);
    b.put(0, 8);                       // mapping 0
    b.put(1, 1);                       // framing
    std::vector<u8> setup = header(5);
    setup.insert(setup.end(), b.bytes.begin(), b.bytes.end());

    vfs::Bytes file;
    u32 seq = 0;
    const auto page = [&](const std::vector<std::vector<u8>>& pkts, u8 flags, u64 granule)
    {
        std::vector<u8> lacing, body;
        for (const auto& p : pkts)
        {
            size_t n = p.size();
            while (n >= 255)
            {
                lacing.push_back(255);
                n -= 255;
            }
            lacing.push_back(static_cast<u8>(n));
            body.insert(body.end(), p.begin(), p.end());
        }
        std::vector<u8> pg{'O', 'g', 'g', 'S', 0, flags};
        le(pg, granule, 8);
        le(pg, 0xB10C, 4);
        le(pg, seq++, 4);
        le(pg, 0, 4); // CRC, filled below
        pg.push_back(static_cast<u8>(lacing.size()));
        pg.insert(pg.end(), lacing.begin(), lacing.end());
        pg.insert(pg.end(), body.begin(), body.end());
        u32 crc = 0;
        for (u8 byte : pg)
        {
            crc ^= static_cast<u32>(byte) << 24;
            for (int k = 0; k < 8; ++k) crc = (crc & 0x80000000u) ? (crc << 1) ^ 0x04C11DB7u : crc << 1;
        }
        for (int i = 0; i < 4; ++i) pg[22 + i] = static_cast<u8>(crc >> (8 * i));
        file.insert(file.end(), pg.begin(), pg.end());
    };
    page({ident}, 0x02, 0);
    page({comment, setup}, 0, 0);
    page(std::vector<std::vector<u8>>(packets, std::vector<u8>{0}), 0x04, static_cast<u64>(packets - 1) * 128);
    return file;
}

} // namespace

TEST_CASE("Ogg Vorbis files decode, stream and rewind")
{
    const vfs::Bytes ogg = makeSilentVorbis(2, 22050, 101);
    std::string err;
    auto dec = openDecoder(std::make_unique<vfs::MemoryReadStream>(ogg), "music/test.OGG", &err);
    INFO(err);
    REQUIRE(dec);
    CHECK(dec->sampleRate() == 22050);
    CHECK(dec->channels() == 2);
    CHECK(dec->frames() == 12800);

    std::vector<float> piece(2 * 1000, 1.0f);
    CHECK(dec->read(piece.data(), 1000) == 1000);
    CHECK(maxAbs(piece) == 0.0f); // silence, as built
    CHECK(dec->rewind());
    auto all = decodeAll(*dec);
    REQUIRE(all);
    CHECK(all->frames() == 12800);

    // Mono, and as a streamed music track in the engine.
    auto mono = openVorbis(std::make_unique<vfs::MemoryReadStream>(makeSilentVorbis(1, 44100, 11)), &err);
    REQUIRE(mono);
    CHECK(mono->channels() == 1);
    CHECK(mono->frames() == 1280);

    CHECK(isAudioFile("a/b.ogg"));
    CHECK_FALSE(openDecoder(std::make_unique<vfs::MemoryReadStream>(encodeWav16(constant(8000, 0.1f, 0.0f))), "x.ogg", &err));
    CHECK(err.find("Ogg") != std::string::npos);
    vfs::Bytes broken = ogg;
    broken.resize(60); // the first page cut short
    CHECK_FALSE(openVorbis(std::make_unique<vfs::MemoryReadStream>(broken), &err));
}

TEST_CASE("WAV files decode: 8/16-bit PCM, mono and stereo")
{
    const SoundBuffer src = sine(44100, 2, 0.1f);
    auto dec = openDecoder(std::make_unique<vfs::MemoryReadStream>(encodeWav16(src)), "x.WAV");
    REQUIRE(dec);
    CHECK(dec->sampleRate() == 44100);
    CHECK(dec->channels() == 2);
    CHECK(dec->frames() == src.frames());
    auto all = decodeAll(*dec);
    REQUIRE(all);
    REQUIRE(all->samples.size() == src.samples.size());
    for (size_t i = 0; i < src.samples.size(); i += 97) CHECK(all->samples[i] == doctest::Approx(src.samples[i]).epsilon(0.001));

    // Streamed in pieces and rewound: the same frames again.
    std::vector<float> piece(100 * 2);
    CHECK(dec->rewind());
    CHECK(dec->read(piece.data(), 100) == 100);
    CHECK(piece[10] == doctest::Approx(src.samples[10]).epsilon(0.001));

    // 8-bit unsigned.
    vfs::Bytes b8 = encodeWav16(constant(8000, 0.01f, 0.0f));
    b8[34] = 8;                                       // bits per sample
    b8[32] = 1;                                       // block align
    const u32 frames = (static_cast<u32>(b8.size()) - 44);
    b8.resize(44 + frames / 2);
    std::fill(b8.begin() + 44, b8.end(), u8{192});    // +0.5
    const u32 dataBytes = frames / 2;
    std::memcpy(b8.data() + 40, &dataBytes, 4);
    auto d8 = openWav(std::make_unique<vfs::MemoryReadStream>(b8));
    REQUIRE(d8);
    float s = 0.0f;
    CHECK(d8->read(&s, 1) == 1);
    CHECK(s == doctest::Approx(0.5f));

    std::string err;
    CHECK_FALSE(openWav(std::make_unique<vfs::MemoryReadStream>(vfs::Bytes{1, 2, 3}), &err));
    CHECK_FALSE(err.empty());
    CHECK_FALSE(openDecoder(std::make_unique<vfs::MemoryReadStream>(vfs::Bytes{}), "song.mp3", &err));
}

TEST_CASE("Mixer plays, resamples, fades and stops voices")
{
    Mixer m(48000);
    auto snd = std::make_shared<const SoundBuffer>(constant(24000, 0.5f, 0.5f));
    VoiceParams p;
    p.gain = 0.5f;
    const VoiceId v = m.play(snd, p);
    REQUIRE(v);
    std::vector<float> out(2 * 1000);
    m.mix(out.data(), 1000);
    CHECK(out[100] == doctest::Approx(0.25f));
    CHECK(out[101] == doctest::Approx(0.25f)); // mono on both sides

    // 24 kHz into 48 kHz: 0.5 s of source (12000 frames) lasts 24000 output frames.
    std::vector<float> rest(2 * 22000);
    m.mix(rest.data(), 22000);
    CHECK(m.playing(v));
    CHECK(rest[2 * 21999] == doctest::Approx(0.25f));
    m.mix(out.data(), 1000);
    m.mix(out.data(), 1000);
    CHECK_FALSE(m.playing(v));

    // Bus gains.
    const VoiceId u = m.play(snd, VoiceParams{.bus = Bus::Ui});
    m.setBusGain(Bus::Ui, 0.0f);
    m.mix(out.data(), 1000);
    CHECK(maxAbs(out) == 0.0f);
    m.setBusGain(Bus::Ui, 1.0f);

    // A fade-out stops the voice when it reaches silence.
    m.stop(u, 0.01f); // 480 frames
    m.mix(out.data(), 1000);
    CHECK_FALSE(m.playing(u));
    CHECK(std::abs(out[2 * 600]) == 0.0f);

    // Fade in from silence.
    VoiceParams f;
    f.fadeIn = 0.02f; // 960 frames
    const VoiceId w = m.play(snd, f);
    m.mix(out.data(), 1000);
    CHECK(out[0] == doctest::Approx(0.0f));
    CHECK(out[2 * 480] == doctest::Approx(0.25f).epsilon(0.02));
    CHECK(out[2 * 999] == doctest::Approx(0.5f));
    m.stop(w);
    CHECK_FALSE(m.playing(w));
}

TEST_CASE("Mixer: spatial voices fall off with distance and pan")
{
    Mixer m(48000);
    auto snd = std::make_shared<const SoundBuffer>(constant(48000, 1.0f, 1.0f));
    m.setListener({0, 0, 0}, {0, 0, -1}); // facing -Z: +X is to the right
    VoiceParams p;
    p.spatial = true;
    p.minDistance = 1.0f;
    p.maxDistance = 10.0f;
    p.position = {5, 0, 0};
    const VoiceId v = m.play(snd, p);
    std::vector<float> out(2 * 256);
    m.mix(out.data(), 256);
    CHECK(out[2 * 200 + 1] > out[2 * 200]);   // louder on the right
    CHECK(out[2 * 200 + 1] < 1.0f);            // and quieter than at the listener
    CHECK(out[2 * 200] > 0.0f);                // the far ear still hears it
    m.setPosition(v, {20, 0, 0});              // past maxDistance
    m.mix(out.data(), 256);
    m.mix(out.data(), 256);
    CHECK(maxAbs(out) == 0.0f);
}

TEST_CASE("Mixer: voice stealing keeps music")
{
    Mixer m(48000);
    auto snd = std::make_shared<const SoundBuffer>(constant(48000, 1.0f, 0.1f));
    auto stream = std::make_shared<StreamBuffer>(48000, 1, 4800);
    const VoiceId music = m.playStream(stream, VoiceParams{.bus = Bus::Music});
    for (size_t i = 0; i < Mixer::kMaxVoices + 5; ++i) m.play(snd, {});
    CHECK(m.playing(music));
    CHECK(m.stats().voices == Mixer::kMaxVoices);
    CHECK(m.stats().stolen >= 6);
}

TEST_CASE("StreamBuffer wraps and a stream voice plays what was written")
{
    StreamBuffer b(48000, 2, 100);
    std::vector<float> in(2 * 70, 0.25f), out(2 * 70);
    CHECK(b.write(in.data(), 70) == 70);
    CHECK(b.read(out.data(), 50) == 50);
    CHECK(b.write(in.data(), 70) == 70); // wraps around the end
    CHECK(b.availableFrames() == 90);
    CHECK(b.write(in.data(), 70) == 10); // full
    CHECK(b.read(out.data(), 70) == 70);
    CHECK(out[2 * 69 + 1] == 0.25f);

    Mixer m(48000);
    auto s = std::make_shared<StreamBuffer>(48000, 1, 4800);
    std::vector<float> half(1000, 0.5f);
    s->write(half.data(), 1000);
    const VoiceId v = m.playStream(s, {});
    std::vector<float> mixed(2 * 500);
    m.mix(mixed.data(), 500);
    CHECK(mixed[2 * 250] == doctest::Approx(0.5f));
    m.mix(mixed.data(), 500);
    m.mix(mixed.data(), 500); // starved: silence, still playing
    CHECK(m.playing(v));
    CHECK(m.stats().underruns > 0);
    s->finish();
    m.mix(mixed.data(), 500);
    CHECK_FALSE(m.playing(v));
}

TEST_CASE("Audio definitions parse and report errors")
{
    AudioDefs defs;
    std::vector<std::string> errors;
    CHECK(parseSoundEvents(R"({ "events": { "a": { "sound": "sfx/a.wav", "volume": [0.2, 0.4], "pitch": 1.5, "bus": "ui" } } })", "e.json", defs, errors));
    REQUIRE(defs.event("a"));
    CHECK(defs.event("a")->sounds.front() == "assets:/audio/sfx/a.wav");
    CHECK(defs.event("a")->volumeMax == doctest::Approx(0.4f));
    CHECK(defs.event("a")->pitchMin == doctest::Approx(1.5f));
    CHECK(defs.event("a")->bus == Bus::Ui);

    CHECK_FALSE(parseSoundEvents(R"({ "events": { "b": { "volume": 1 }, "c": { "sound": "../x.wav" }, "d": { "sound": "x.wav", "bus": "loud" } } })", "e.json", defs, errors));
    CHECK(errors.size() == 3);
    CHECK_FALSE(defs.event("b"));

    errors.clear();
    CHECK(parseMusicZones(R"({ "zones": [
        { "id": "t", "music": "music/t.wav", "stamp": "outpost", "padding": 8, "priority": 3 },
        { "id": "q", "music": "", "box": { "min": [0, 0, 0], "max": [-4, 10, 4] } },
        { "id": "d", "music": "m.wav", "everywhere": true, "realm": "dungeon:crypt" } ] })",
        "z.json", defs, errors));
    REQUIRE(defs.zones.size() == 3);
    CHECK(defs.zones[0].shape == ZoneShape::Stamp);
    CHECK(defs.zones[1].music.empty());
    CHECK(defs.zones[1].boxMin.x == -4.0f);
    CHECK(defs.zones[2].dungeon == "crypt");
    CHECK_FALSE(parseMusicZones(R"({ "zones": [ { "id": "x", "music": "a.wav" }, { "id": "y", "music": "a.wav", "everywhere": true, "circle": { "center": [0, 0], "radius": 1 } },
        { "id": "t", "music": "a.wav", "everywhere": true }, { "id": "s", "music": "a.wav", "stamp": "x", "realm": "dungeon" } ] })",
        "z.json", defs, errors));
    CHECK(errors.size() == 4);
}

TEST_CASE("Music zones: priority, ties, hysteresis, realms and stamps")
{
    std::vector<MusicZoneDef> zones(4);
    zones[0].id = "wide";
    zones[0].shape = ZoneShape::Circle;
    zones[0].radius = 20.0f;
    zones[0].priority = 1;
    zones[1].id = "town";
    zones[1].shape = ZoneShape::Stamp;
    zones[1].stamp = "outpost";
    zones[1].padding = 2.0f;
    zones[1].priority = 5;
    zones[2].id = "dungeon";
    zones[2].shape = ZoneShape::Everywhere;
    zones[2].realm = ZoneRealm::Dungeon;
    zones[2].dungeon = "crypt";
    zones[3].id = "wide_too";
    zones[3].shape = ZoneShape::Sphere;
    zones[3].radius = 5.0f;
    zones[3].center = {50, 0, 0};
    zones[3].priority = 1;

    MusicZoneTracker t;
    t.setZones(&zones);
    const StampArea outpost{"outpost", 10, 10, 20, 20};
    ZoneContext ctx;
    ctx.stamps = std::span(&outpost, 1);

    ctx.position = {0, 0, 0};
    CHECK(t.update(ctx) == 0);
    ctx.position = {9, 0, 9}; // inside the padding of the outpost, and still in "wide"
    CHECK(t.update(ctx) == 1);
    ctx.position = {6, 0, 6}; // 2.8 m past the padded footprint: still inside (exit margin 4)
    CHECK(t.update(ctx) == 1);
    ctx.position = {0, 0, 0};
    CHECK(t.update(ctx) == 0);
    ctx.position = {23, 0, 0}; // 3 m out of "wide": not entered again after leaving? it never left
    CHECK(t.update(ctx) == 0);
    ctx.position = {30, 0, 0};
    CHECK(t.update(ctx) == -1);
    ctx.position = {23, 0, 0}; // outside, within the exit margin: entering needs the inside
    CHECK(t.update(ctx) == -1);

    // Equal priority: the zone entered last wins.
    zones[3].center = {15, 0, 0};
    ctx.position = {14, 0, 0}; // "wide" entered, then the sphere in the same update: lower index first
    CHECK(t.update(ctx) == 3);

    ctx.inDungeon = true;
    ctx.dungeonId = "crypt";
    CHECK(t.update(ctx) == 2); // overworld zones don't count in a dungeon
    ctx.dungeonId = "other";
    CHECK(t.update(ctx) == -1);
}

TEST_CASE("AudioEngine: events, cooldowns, instance limits and zone music crossfades")
{
    vfs::Vfs vfs;
    vfs.mount("assets", audioFiles(), 0);
    AudioEngine engine(vfs, 48000);
    CHECK(engine.load().empty());
    CHECK(engine.stats().sounds == 1);

    engine.update(0.0);
    CHECK(engine.post("beep"));
    CHECK_FALSE(engine.post("nope"));
    CHECK(engine.post("slow"));
    CHECK_FALSE(engine.post("slow")); // cooling down
    engine.update(2.0);
    CHECK(engine.post("slow"));

    const glm::vec3 near{1, 0, 0}, far{100, 0, 0};
    CHECK(engine.post("step", near));
    CHECK(engine.post("step", near));
    CHECK_FALSE(engine.post("step", near)); // maxInstances 2
    engine.mixer().stopAll(Bus::Sfx);
    CHECK_FALSE(engine.post("step", far)); // out of earshot

    std::vector<float> out(2 * 4800);
    ZoneContext ctx;
    ctx.position = {0, 0, 0};
    engine.updateZones(ctx);
    CHECK(engine.stats().zone == "square"); // priority 9 beats the town's 5
    CHECK(engine.stats().music == "assets:/audio/music/b.wav");
    engine.fillStreamsNow();
    for (int i = 0; i < 6; ++i) engine.mix(out.data(), 4800); // 0.6 s: faded in
    CHECK(out[2 * 4000] == doctest::Approx(0.25f).epsilon(0.01));

    // Into the town: b fades out, a fades in; then back: b comes back without restarting.
    ctx.position = {8, 0, 0};
    engine.updateZones(ctx);
    CHECK(engine.stats().zone == "town");
    CHECK(engine.stats().fadingTracks == 1);
    engine.fillStreamsNow();
    for (int i = 0; i < 6; ++i)
    {
        engine.fillStreamsNow();
        engine.mix(out.data(), 4800);
    }
    engine.update(3.0);
    CHECK(engine.stats().fadingTracks == 0);
    CHECK(engine.stats().streams == 1);
    CHECK(out[2 * 4000] == doctest::Approx(0.5f).epsilon(0.01));

    // Out of every zone: silence after the fade.
    ctx.position = {100, 0, 0};
    engine.updateZones(ctx);
    CHECK(engine.stats().music.empty());
    for (int i = 0; i < 7; ++i) engine.mix(out.data(), 4800);
    engine.update(4.0);
    CHECK(maxAbs(out) == 0.0f);
    CHECK(engine.stats().streams == 0);

    // A dungeon: its everywhere zone.
    ctx.inDungeon = true;
    ctx.dungeonId = "crypt";
    engine.updateZones(ctx);
    CHECK(engine.stats().zone == "crypt");

    // An Ogg track streams like a WAV one.
    ctx.dungeonId = "ogg";
    engine.updateZones(ctx);
    CHECK(engine.stats().music == "assets:/audio/music/quiet.ogg");
    engine.fillStreamsNow();
    for (int i = 0; i < 4; ++i) engine.mix(out.data(), 4800);
    CHECK(engine.mixer().stats().underruns == 0);
}

TEST_CASE("The shipped audio definitions load and every file decodes")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    const vfs::Vfs& vfs = assets.vfs;
    std::vector<std::string> errors;
    const AudioDefs defs = loadAudioDefs(vfs, errors);
    for (const auto& e : errors) INFO(e);
    CHECK(errors.empty());
    CHECK(defs.event("ui.click"));
    CHECK(defs.event("anim.footstep"));
    CHECK_FALSE(defs.zones.empty());
    for (const auto& p : checkAudioFiles(vfs, defs)) FAIL_CHECK(p);

    // The zone music is Ogg Vorbis made by an encoder (not the hand-built test file): it decodes
    // to sound, as long as the encoder said, and loops back to the start.
    for (const auto& z : defs.zones)
    {
        if (z.music.empty() || !z.music.ends_with(".ogg")) continue;
        INFO(z.music);
        auto dec = openDecoder(vfs.openRead(z.music), z.music);
        REQUIRE(dec);
        const u64 frames = dec->frames();
        CHECK(frames > dec->sampleRate() * 10u);
        auto all = decodeAll(*dec);
        REQUIRE(all);
        CHECK(all->frames() == frames);
        CHECK(maxAbs(all->samples) > 0.3f);
        CHECK(dec->rewind());
        std::vector<float> first(dec->channels() * 64u);
        CHECK(dec->read(first.data(), 64) == 64);
        CHECK(first[10] == doctest::Approx(all->samples[10]));
    }
}
