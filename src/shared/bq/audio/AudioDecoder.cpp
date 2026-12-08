#include "bq/audio/AudioDecoder.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <format>

// The header half of stb_vorbis (the implementation is compiled in the stb library, premake/deps.lua).
#define STB_VORBIS_HEADER_ONLY
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include <stb_vorbis.c>

namespace bq::audio
{
namespace
{

constexpr u16 kFormatPcm = 1, kFormatFloat = 3, kFormatExtensible = 0xFFFE;

u16 le16(const u8* p) { return static_cast<u16>(p[0] | (p[1] << 8)); }
u32 le32(const u8* p) { return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) | (static_cast<u32>(p[2]) << 16) | (static_cast<u32>(p[3]) << 24); }

bool fail(std::string* err, std::string msg)
{
    if (err) *err = std::move(msg);
    return false;
}

std::string lowerExtension(std::string_view path)
{
    const auto dot = path.rfind('.');
    if (dot == std::string_view::npos) return {};
    std::string ext(path.substr(dot));
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext;
}

class WavDecoder final : public AudioDecoder
{
public:
    bool open(std::unique_ptr<vfs::IReadStream> in, std::string* err)
    {
        m_in = std::move(in);
        std::array<u8, 12> riff{};
        if (m_in->read(riff.data(), riff.size()) != riff.size() || std::memcmp(riff.data(), "RIFF", 4) != 0 || std::memcmp(riff.data() + 8, "WAVE", 4) != 0)
            return fail(err, "not a RIFF/WAVE file");
        bool haveFmt = false;
        // Walk the chunks to "fmt " and "data" (others, such as LIST, are skipped).
        for (;;)
        {
            std::array<u8, 8> hdr{};
            if (m_in->read(hdr.data(), hdr.size()) != hdr.size()) return fail(err, haveFmt ? "no data chunk" : "no fmt chunk");
            const u32 size = le32(hdr.data() + 4);
            const u64 body = m_in->tell();
            if (std::memcmp(hdr.data(), "fmt ", 4) == 0)
            {
                if (size < 16) return fail(err, "fmt chunk too small");
                std::array<u8, 40> fmt{};
                const size_t want = std::min<size_t>(size, fmt.size());
                if (m_in->read(fmt.data(), want) != want) return fail(err, "truncated fmt chunk");
                m_format = le16(fmt.data());
                m_channels = le16(fmt.data() + 2);
                m_rate = le32(fmt.data() + 4);
                m_bits = le16(fmt.data() + 14);
                if (m_format == kFormatExtensible)
                {
                    if (size < 40) return fail(err, "extensible fmt chunk too small");
                    m_format = le16(fmt.data() + 24); // the sub-format GUID starts with the format tag
                }
                haveFmt = true;
            }
            else if (std::memcmp(hdr.data(), "data", 4) == 0)
            {
                if (!haveFmt) return fail(err, "data chunk before fmt chunk");
                m_dataStart = body;
                // Some writers leave the size at 0 or 0xFFFFFFFF while streaming: use the rest of the file.
                const u64 rest = m_in->size() - body;
                m_dataBytes = (size == 0 || size == 0xFFFFFFFFu || size > rest) ? rest : size;
                break;
            }
            if (!m_in->seek(body + size + (size & 1u))) return fail(err, "truncated chunk");
        }
        if (m_channels < 1 || m_channels > 2) return fail(err, std::format("{} channels (only mono and stereo)", m_channels));
        if (m_rate < 4000 || m_rate > 192000) return fail(err, std::format("sample rate {} Hz", m_rate));
        const bool pcm = m_format == kFormatPcm && (m_bits == 8 || m_bits == 16 || m_bits == 24 || m_bits == 32);
        const bool flt = m_format == kFormatFloat && m_bits == 32;
        if (!pcm && !flt) return fail(err, std::format("unsupported encoding (format {}, {} bits)", m_format, m_bits));
        m_frameBytes = static_cast<u32>(m_channels) * (m_bits / 8u);
        m_frames = m_dataBytes / m_frameBytes;
        return true;
    }

    u32 sampleRate() const override { return m_rate; }
    u16 channels() const override { return m_channels; }
    u64 frames() const override { return m_frames; }

    size_t read(float* out, size_t frames) override
    {
        size_t done = 0;
        while (done < frames && m_pos < m_frames)
        {
            const size_t n = static_cast<size_t>(std::min<u64>({frames - done, m_frames - m_pos, kChunkFrames}));
            m_raw.resize(n * m_frameBytes);
            const size_t got = m_in->read(m_raw.data(), m_raw.size()) / m_frameBytes;
            if (got == 0)
            {
                m_frames = m_pos; // truncated file: stop here
                break;
            }
            convert(m_raw.data(), out + done * m_channels, got * m_channels);
            done += got;
            m_pos += got;
        }
        return done;
    }

    bool rewind() override
    {
        if (!m_in->seek(m_dataStart)) return false;
        m_pos = 0;
        return true;
    }

private:
    static constexpr u64 kChunkFrames = 4096;

    void convert(const u8* src, float* dst, size_t samples) const
    {
        switch (m_bits)
        {
            case 8:
                for (size_t i = 0; i < samples; ++i) dst[i] = (static_cast<float>(src[i]) - 128.0f) / 128.0f;
                break;
            case 16:
                for (size_t i = 0; i < samples; ++i) dst[i] = static_cast<float>(static_cast<i16>(le16(src + i * 2))) / 32768.0f;
                break;
            case 24:
                for (size_t i = 0; i < samples; ++i)
                {
                    const u8* p = src + i * 3;
                    const i32 v = static_cast<i32>(static_cast<u32>(p[0]) << 8 | static_cast<u32>(p[1]) << 16 | static_cast<u32>(p[2]) << 24) >> 8;
                    dst[i] = static_cast<float>(v) / 8388608.0f;
                }
                break;
            default: // 32
                for (size_t i = 0; i < samples; ++i)
                {
                    const u32 bits = le32(src + i * 4);
                    if (m_format == kFormatFloat)
                    {
                        float f;
                        std::memcpy(&f, &bits, sizeof f);
                        dst[i] = std::clamp(f, -1.0f, 1.0f);
                    }
                    else
                        dst[i] = static_cast<float>(static_cast<double>(static_cast<i32>(bits)) / 2147483648.0);
                }
                break;
        }
    }

    std::unique_ptr<vfs::IReadStream> m_in;
    u16 m_format = 0, m_channels = 0, m_bits = 0;
    u32 m_rate = 0, m_frameBytes = 0;
    u64 m_dataStart = 0, m_dataBytes = 0, m_frames = 0, m_pos = 0;
    std::vector<u8> m_raw;
};

// Ogg Vorbis through stb_vorbis. The compressed file stays in memory (music compresses to about
// 1 MB a minute) and is decoded a piece at a time as the stream asks for frames. Files with more
// than two channels are mixed down to stereo by stb_vorbis.
class VorbisDecoder final : public AudioDecoder
{
public:
    ~VorbisDecoder() override
    {
        if (m_vorbis) stb_vorbis_close(m_vorbis);
    }

    bool open(std::unique_ptr<vfs::IReadStream> in, std::string* err)
    {
        const u64 size = in->size();
        if (size < 28 || size > 0x7FFFFFFFu) return fail(err, "not an Ogg Vorbis file (size)");
        m_data.resize(static_cast<size_t>(size));
        if (!in->seek(0) || in->read(m_data.data(), m_data.size()) != m_data.size()) return fail(err, "truncated file");
        if (std::memcmp(m_data.data(), "OggS", 4) != 0) return fail(err, "not an Ogg file");
        int error = 0;
        m_vorbis = stb_vorbis_open_memory(m_data.data(), static_cast<int>(m_data.size()), &error, nullptr);
        if (!m_vorbis) return fail(err, std::format("not a Vorbis stream this reads (stb_vorbis error {})", error));
        const stb_vorbis_info info = stb_vorbis_get_info(m_vorbis);
        if (info.channels < 1) return fail(err, "no channels");
        if (info.sample_rate < 4000 || info.sample_rate > 192000) return fail(err, std::format("sample rate {} Hz", info.sample_rate));
        m_rate = info.sample_rate;
        m_channels = static_cast<u16>(std::min(info.channels, 2));
        const auto length = stb_vorbis_stream_length_in_samples64(m_vorbis);
        m_frames = length > 0 ? static_cast<u64>(length) : 0;
        return true;
    }

    u32 sampleRate() const override { return m_rate; }
    u16 channels() const override { return m_channels; }
    u64 frames() const override { return m_frames; }

    size_t read(float* out, size_t frames) override
    {
        size_t done = 0;
        while (done < frames)
        {
            const size_t want = std::min<size_t>(frames - done, 1u << 16);
            const int got = stb_vorbis_get_samples_float_interleaved(m_vorbis, m_channels, out + done * m_channels, static_cast<int>(want * m_channels));
            if (got <= 0) break;
            done += static_cast<size_t>(got);
        }
        return done;
    }

    bool rewind() override { return stb_vorbis_seek_start(m_vorbis) != 0; }

private:
    std::vector<u8> m_data;
    stb_vorbis* m_vorbis = nullptr;
    u32 m_rate = 0;
    u16 m_channels = 0;
    u64 m_frames = 0;
};

} // namespace

std::unique_ptr<AudioDecoder> openVorbis(std::unique_ptr<vfs::IReadStream> in, std::string* err)
{
    if (!in)
    {
        fail(err, "file not found");
        return nullptr;
    }
    auto dec = std::make_unique<VorbisDecoder>();
    if (!dec->open(std::move(in), err)) return nullptr;
    return dec;
}

std::unique_ptr<AudioDecoder> openWav(std::unique_ptr<vfs::IReadStream> in, std::string* err)
{
    if (!in)
    {
        fail(err, "file not found");
        return nullptr;
    }
    auto dec = std::make_unique<WavDecoder>();
    if (!dec->open(std::move(in), err)) return nullptr;
    return dec;
}

bool isAudioFile(std::string_view path)
{
    const std::string ext = lowerExtension(path);
    return ext == ".wav" || ext == ".ogg";
}

std::unique_ptr<AudioDecoder> openDecoder(std::unique_ptr<vfs::IReadStream> in, std::string_view path, std::string* err)
{
    const std::string ext = lowerExtension(path);
    if (ext == ".wav") return openWav(std::move(in), err);
    if (ext == ".ogg") return openVorbis(std::move(in), err);
    fail(err, std::format("unsupported audio format '{}' (use .wav or .ogg)", ext));
    return nullptr;
}

std::optional<SoundBuffer> decodeAll(AudioDecoder& dec, std::string* err)
{
    SoundBuffer out;
    out.sampleRate = dec.sampleRate();
    out.channels = dec.channels();
    // Read in pieces: a stream's length can be unknown or a little off (Vorbis).
    constexpr size_t kChunk = 1u << 15;
    size_t total = 0;
    out.samples.reserve(static_cast<size_t>(dec.frames()) * out.channels);
    for (;;)
    {
        out.samples.resize((total + kChunk) * out.channels);
        const size_t got = dec.read(out.samples.data() + total * out.channels, kChunk);
        total += got;
        if (got == 0) break;
    }
    out.samples.resize(total * out.channels);
    if (total == 0)
    {
        fail(err, "no audio frames");
        return std::nullopt;
    }
    return out;
}

vfs::Bytes encodeWav16(const SoundBuffer& sound)
{
    vfs::Bytes b;
    const auto put16 = [&](u32 v)
    { b.push_back(static_cast<u8>(v)); b.push_back(static_cast<u8>(v >> 8)); };
    const auto put32 = [&](u32 v)
    { put16(v & 0xFFFFu); put16(v >> 16); };
    const auto tag = [&](const char* t)
    { b.insert(b.end(), t, t + 4); };
    const u32 dataBytes = static_cast<u32>(sound.samples.size() * 2);
    tag("RIFF");
    put32(36 + dataBytes);
    tag("WAVE");
    tag("fmt ");
    put32(16);
    put16(kFormatPcm);
    put16(sound.channels);
    put32(sound.sampleRate);
    put32(sound.sampleRate * sound.channels * 2u);
    put16(sound.channels * 2u);
    put16(16);
    tag("data");
    put32(dataBytes);
    for (float s : sound.samples)
        put16(static_cast<u16>(static_cast<i16>(std::lround(std::clamp(s, -1.0f, 1.0f) * 32767.0f))));
    return b;
}

} // namespace bq::audio
