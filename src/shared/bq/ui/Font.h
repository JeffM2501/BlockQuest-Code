#pragma once
// Game UI text (Stage 6B, docs/GAME_UI.md): TrueType fonts rasterized with stb_truetype into a
// CPU-side RGBA atlas the client uploads. GPU-free so layout and text are unit-tested.
#include "bq/core/Types.h"

#include <glm/vec2.hpp>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace bq::ui
{

struct IRect
{
    i32 x = 0, y = 0, w = 0, h = 0;
};

// Next code point from UTF-8 at `i` (advanced past it). Malformed bytes decode as U+FFFD, one byte at a time.
u32 decodeUtf8(std::string_view s, size_t& i);
void appendUtf8(std::string& out, u32 cp);

// RGBA8 texture filled by a shelf packer (glyphs and UI images). The client re-uploads it when
// `version` changes.
class Atlas
{
public:
    explicit Atlas(i32 size = 1024);
    std::optional<IRect> allocate(i32 w, i32 h); // with a 1-pixel gap; nullopt when full
    void blitRgba(const IRect& r, const u8* rgba);
    void blitAlpha(const IRect& r, const u8* alpha); // white pixels with this alpha
    void clear();
    i32 size() const { return m_size; }
    const std::vector<u8>& pixels() const { return m_pixels; }
    u32 version() const { return m_version; }
    // Rows changed since the last call ([y0, y1); empty when nothing changed). The client uploads
    // just those rows. A cleared atlas reports every row.
    std::pair<i32, i32> takeDirtyRows() const;
    IRect white() const { return m_white; } // a 2x2 opaque white patch (solid fills)

private:
    i32 m_size;
    std::vector<u8> m_pixels;
    i32 m_shelfX = 0, m_shelfY = 0, m_shelfH = 0;
    u32 m_version = 1;
    IRect m_white;
    mutable i32 m_dirtyY0 = 0, m_dirtyY1 = 0;
    void touch(i32 y0, i32 y1);
};

struct Glyph
{
    IRect rect;               // in the atlas (w = 0: nothing to draw, e.g. space)
    glm::vec2 offset{0.0f};   // from the pen position (baseline) to the rect's top-left
    float advance = 0.0f;
};

class FontFile; // the parsed TTF (shared by every size)

// One font at one pixel size.
class FontFace
{
public:
    FontFace(std::shared_ptr<FontFile> file, float pixelHeight);
    float size() const { return m_px; }
    float ascent() const { return m_ascent; }
    float descent() const { return m_descent; } // negative
    float lineHeight() const { return m_lineHeight; }
    float advance(u32 cp) const;
    float kerning(u32 a, u32 b) const;
    bool hasGlyph(u32 cp) const;
    // Rasterizes on first use into `atlas`.
    const Glyph& glyph(u32 cp, Atlas& atlas);
    // Width of one line (no wrapping; newlines ignored).
    float width(std::string_view text) const;

private:
    std::shared_ptr<FontFile> m_file;
    float m_px, m_scale, m_ascent, m_descent, m_lineHeight;
    std::unordered_map<u32, Glyph> m_glyphs;
};

class FontFile
{
public:
    static std::shared_ptr<FontFile> load(std::vector<u8> ttf, std::string* error = nullptr);
    ~FontFile();
    const void* info() const { return m_info.get(); }
    const u8* data() const { return m_data.data(); }

private:
    FontFile() = default;
    std::vector<u8> m_data;
    std::shared_ptr<void> m_info; // stbtt_fontinfo
    friend class FontFace;
};

struct TextLine
{
    size_t begin = 0, end = 0; // byte range (trailing spaces and the newline excluded)
    float width = 0.0f;
};
// Splits at newlines, and at spaces to fit maxWidth (<= 0: no wrapping). A word longer than the
// line is broken between characters.
std::vector<TextLine> wrapText(const FontFace& face, std::string_view text, float maxWidth);
glm::vec2 measureText(const FontFace& face, std::string_view text, float maxWidth = 0.0f);

} // namespace bq::ui
