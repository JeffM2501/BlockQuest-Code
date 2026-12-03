#include "bq/ui/Font.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#if defined(_MSC_VER)
#pragma warning(disable : 4505) // stb_truetype functions we don't call
#pragma warning(push, 0)
#elif defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "stb_truetype.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace bq::ui
{

// ---- UTF-8 ------------------------------------------------------------------------------------

u32 decodeUtf8(std::string_view s, size_t& i)
{
    const u8 c = static_cast<u8>(s[i]);
    const size_t len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 :
        (c >> 4) == 0xE                               ? 3 :
        (c >> 3) == 0x1E                              ? 4 :
                                                        0;
    if (len == 0 || i + len > s.size())
    {
        ++i;
        return 0xFFFD;
    }
    u32 cp = len == 1 ? c : len == 2 ? (c & 0x1Fu) :
        len == 3                     ? (c & 0x0Fu) :
                                       (c & 0x07u);
    for (size_t k = 1; k < len; ++k)
    {
        const u8 cc = static_cast<u8>(s[i + k]);
        if ((cc & 0xC0) != 0x80)
        {
            ++i;
            return 0xFFFD;
        }
        cp = (cp << 6) | (cc & 0x3Fu);
    }
    i += len;
    return cp;
}

void appendUtf8(std::string& out, u32 cp)
{
    if (cp < 0x80) out += static_cast<char>(cp);
    else if (cp < 0x800)
    {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
    else if (cp < 0x10000)
    {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
    else
    {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

// ---- atlas ------------------------------------------------------------------------------------

Atlas::Atlas(i32 size) : m_size(size)
{
    clear();
}

void Atlas::touch(i32 y0, i32 y1)
{
    if (m_dirtyY0 == m_dirtyY1)
    {
        m_dirtyY0 = y0;
        m_dirtyY1 = y1;
    }
    else
    {
        m_dirtyY0 = std::min(m_dirtyY0, y0);
        m_dirtyY1 = std::max(m_dirtyY1, y1);
    }
    ++m_version;
}

std::pair<i32, i32> Atlas::takeDirtyRows() const
{
    const std::pair<i32, i32> r{m_dirtyY0, m_dirtyY1};
    m_dirtyY0 = m_dirtyY1 = 0;
    return r;
}

void Atlas::clear()
{
    m_pixels.assign(static_cast<size_t>(m_size) * m_size * 4, 0);
    m_shelfX = m_shelfY = m_shelfH = 0;
    touch(0, m_size);
    const std::vector<u8> white(4 * 4, 255);
    if (auto r = allocate(2, 2))
    {
        m_white = *r;
        blitRgba(*r, white.data());
    }
}

std::optional<IRect> Atlas::allocate(i32 w, i32 h)
{
    if (w <= 0 || h <= 0 || w + 1 > m_size) return std::nullopt;
    if (m_shelfX + w + 1 > m_size)
    {
        m_shelfY += m_shelfH;
        m_shelfX = 0;
        m_shelfH = 0;
    }
    if (m_shelfY + h + 1 > m_size) return std::nullopt;
    IRect r{m_shelfX, m_shelfY, w, h};
    m_shelfX += w + 1;
    m_shelfH = std::max(m_shelfH, h + 1);
    return r;
}

void Atlas::blitRgba(const IRect& r, const u8* rgba)
{
    for (i32 y = 0; y < r.h; ++y)
        std::memcpy(&m_pixels[(static_cast<size_t>(r.y + y) * m_size + r.x) * 4], rgba + static_cast<size_t>(y) * r.w * 4, static_cast<size_t>(r.w) * 4);
    touch(r.y, r.y + r.h);
}

void Atlas::blitAlpha(const IRect& r, const u8* alpha)
{
    for (i32 y = 0; y < r.h; ++y)
        for (i32 x = 0; x < r.w; ++x)
        {
            u8* p = &m_pixels[(static_cast<size_t>(r.y + y) * m_size + r.x + x) * 4];
            p[0] = p[1] = p[2] = 255;
            p[3] = alpha[y * r.w + x];
        }
    touch(r.y, r.y + r.h);
}

// ---- fonts ------------------------------------------------------------------------------------

std::shared_ptr<FontFile> FontFile::load(std::vector<u8> ttf, std::string* error)
{
    std::shared_ptr<FontFile> f(new FontFile());
    f->m_data = std::move(ttf);
    auto info = std::make_shared<stbtt_fontinfo>();
    const int offset = f->m_data.empty() ? -1 : stbtt_GetFontOffsetForIndex(f->m_data.data(), 0);
    if (offset < 0 || !stbtt_InitFont(info.get(), f->m_data.data(), offset))
    {
        if (error) *error = "not a TrueType font";
        return nullptr;
    }
    f->m_info = info;
    return f;
}

FontFile::~FontFile() = default;

static const stbtt_fontinfo* infoOf(const std::shared_ptr<FontFile>& f) { return static_cast<const stbtt_fontinfo*>(f->info()); }

FontFace::FontFace(std::shared_ptr<FontFile> file, float pixelHeight) : m_file(std::move(file)), m_px(pixelHeight)
{
    const stbtt_fontinfo* info = infoOf(m_file);
    m_scale = stbtt_ScaleForPixelHeight(info, pixelHeight);
    int asc = 0, desc = 0, gap = 0;
    stbtt_GetFontVMetrics(info, &asc, &desc, &gap);
    m_ascent = std::round(static_cast<float>(asc) * m_scale);
    m_descent = std::round(static_cast<float>(desc) * m_scale);
    m_lineHeight = std::round(static_cast<float>(asc - desc + gap) * m_scale);
}

float FontFace::advance(u32 cp) const
{
    int adv = 0, lsb = 0;
    stbtt_GetCodepointHMetrics(infoOf(m_file), static_cast<int>(cp), &adv, &lsb);
    return static_cast<float>(adv) * m_scale;
}

float FontFace::kerning(u32 a, u32 b) const
{
    return static_cast<float>(stbtt_GetCodepointKernAdvance(infoOf(m_file), static_cast<int>(a), static_cast<int>(b))) * m_scale;
}

bool FontFace::hasGlyph(u32 cp) const { return stbtt_FindGlyphIndex(infoOf(m_file), static_cast<int>(cp)) != 0; }

const Glyph& FontFace::glyph(u32 cp, Atlas& atlas)
{
    if (auto it = m_glyphs.find(cp); it != m_glyphs.end()) return it->second;
    Glyph g;
    g.advance = advance(cp);
    int w = 0, h = 0, xo = 0, yo = 0;
    u8* bmp = stbtt_GetCodepointBitmap(infoOf(m_file), m_scale, m_scale, static_cast<int>(cp), &w, &h, &xo, &yo);
    if (bmp && w > 0 && h > 0)
        if (auto r = atlas.allocate(w, h))
        {
            atlas.blitAlpha(*r, bmp);
            g.rect = *r;
            g.offset = {static_cast<float>(xo), static_cast<float>(yo)};
        }
    if (bmp) stbtt_FreeBitmap(bmp, nullptr);
    return m_glyphs.emplace(cp, g).first->second;
}

float FontFace::width(std::string_view text) const
{
    float w = 0.0f;
    u32 prev = 0;
    for (size_t i = 0; i < text.size();)
    {
        const u32 cp = decodeUtf8(text, i);
        if (cp == '\n') continue;
        if (prev) w += kerning(prev, cp);
        w += advance(cp);
        prev = cp;
    }
    return w;
}

// ---- wrapping ---------------------------------------------------------------------------------

std::vector<TextLine> wrapText(const FontFace& face, std::string_view text, float maxWidth)
{
    std::vector<TextLine> lines;
    size_t lineStart = 0;
    while (true)
    {
        // One paragraph at a time (up to the next newline).
        const size_t nl = text.find('\n', lineStart);
        const size_t paraEnd = nl == std::string_view::npos ? text.size() : nl;
        size_t start = lineStart;
        if (start == paraEnd) lines.push_back({start, start, 0.0f});
        while (start < paraEnd)
        {
            float w = 0.0f;
            u32 prev = 0;
            size_t i = start, lastSpace = std::string_view::npos, end = paraEnd;
            float widthAtSpace = 0.0f;
            while (i < paraEnd)
            {
                const size_t at = i;
                const u32 cp = decodeUtf8(text, i);
                const float adv = (prev ? face.kerning(prev, cp) : 0.0f) + face.advance(cp);
                if (maxWidth > 0.0f && w + adv > maxWidth && at > start && cp != ' ')
                {
                    end = lastSpace != std::string_view::npos ? lastSpace : at;
                    if (lastSpace != std::string_view::npos) w = widthAtSpace;
                    break;
                }
                if (cp == ' ')
                {
                    lastSpace = at;
                    widthAtSpace = w;
                }
                w += adv;
                prev = cp;
            }
            size_t trimmed = end;
            while (trimmed > start && text[trimmed - 1] == ' ') --trimmed;
            lines.push_back({start, trimmed, end == paraEnd ? face.width(text.substr(start, trimmed - start)) : w});
            start = end;
            while (start < paraEnd && text[start] == ' ') ++start;
        }
        if (nl == std::string_view::npos) break;
        lineStart = nl + 1;
    }
    return lines;
}

glm::vec2 measureText(const FontFace& face, std::string_view text, float maxWidth)
{
    const auto lines = wrapText(face, text, maxWidth);
    float w = 0.0f;
    for (const auto& l : lines) w = std::max(w, l.width);
    return {std::ceil(w), face.lineHeight() * static_cast<float>(std::max<size_t>(1, lines.size()))};
}

} // namespace bq::ui
