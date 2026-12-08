#pragma once
// Audio file decoding: a decoder turns a file into float frames (interleaved, 1 or 2 channels)
// a piece at a time, so music can stream; short sounds are decoded whole into a SoundBuffer.
//
// Formats: WAV (PCM 8/16/24/32-bit integer and 32-bit float, mono or stereo) and Ogg Vorbis
// (stb_vorbis; more than two channels are mixed down to stereo). openDecoder picks the decoder by
// file extension.
#include "bq/core/Types.h"
#include "bq/vfs/FileSource.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bq::audio
{

// A decoded sound in memory: interleaved float samples in -1..1.
struct SoundBuffer
{
    u32 sampleRate = 0;
    u16 channels = 0;
    std::vector<float> samples;
    u64 frames() const { return channels ? samples.size() / channels : 0; }
    double seconds() const { return sampleRate ? static_cast<double>(frames()) / sampleRate : 0.0; }
};

class AudioDecoder
{
public:
    virtual ~AudioDecoder() = default;
    virtual u32 sampleRate() const = 0;
    virtual u16 channels() const = 0;
    virtual u64 frames() const = 0; // total length in frames
    // Decodes up to `frames` frames into `out` (frames * channels floats); 0 at the end.
    virtual size_t read(float* out, size_t frames) = 0;
    // Back to the first frame (looping music).
    virtual bool rewind() = 0;
};

// WAV (RIFF/WAVE). Null and `err` set when the file isn't a WAV this reads.
std::unique_ptr<AudioDecoder> openWav(std::unique_ptr<vfs::IReadStream> in, std::string* err = nullptr);
// Ogg Vorbis. Keeps the compressed file in memory and decodes as frames are read.
std::unique_ptr<AudioDecoder> openVorbis(std::unique_ptr<vfs::IReadStream> in, std::string* err = nullptr);
// The decoder for `path`'s extension (".wav", ".ogg").
std::unique_ptr<AudioDecoder> openDecoder(std::unique_ptr<vfs::IReadStream> in, std::string_view path, std::string* err = nullptr);
// The extensions openDecoder reads (lowercase, with the dot).
bool isAudioFile(std::string_view path);
// Decodes everything left in `dec`.
std::optional<SoundBuffer> decodeAll(AudioDecoder& dec, std::string* err = nullptr);

// A 16-bit PCM WAV file image (tests and the placeholder generator).
vfs::Bytes encodeWav16(const SoundBuffer& sound);

} // namespace bq::audio
