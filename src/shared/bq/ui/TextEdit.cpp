#include "bq/ui/TextEdit.h"

#include <algorithm>

namespace bq::ui
{

namespace
{
bool continuation(char c) { return (static_cast<u8>(c) & 0xC0) == 0x80; }
bool wordChar(char c) { return c != ' '; }
} // namespace

void TextEdit::setText(std::string_view t)
{
    m_text = std::string(t.substr(0, maxBytes));
    while (!m_text.empty() && continuation(m_text.back())) m_text.pop_back(); // never half a character
    m_caret = m_anchor = m_text.size();
}

std::string_view TextEdit::selection() const
{
    const size_t a = std::min(m_anchor, m_caret), b = std::max(m_anchor, m_caret);
    return std::string_view(m_text).substr(a, b - a);
}

size_t TextEdit::prevChar(size_t i) const
{
    if (i == 0) return 0;
    --i;
    while (i > 0 && continuation(m_text[i])) --i;
    return i;
}

size_t TextEdit::nextChar(size_t i) const
{
    if (i >= m_text.size()) return m_text.size();
    ++i;
    while (i < m_text.size() && continuation(m_text[i])) ++i;
    return i;
}

size_t TextEdit::prevWord(size_t i) const
{
    while (i > 0 && !wordChar(m_text[i - 1])) --i;
    while (i > 0 && wordChar(m_text[i - 1])) --i;
    return i;
}

size_t TextEdit::nextWord(size_t i) const
{
    while (i < m_text.size() && wordChar(m_text[i])) ++i;
    while (i < m_text.size() && !wordChar(m_text[i])) ++i;
    return i;
}

void TextEdit::eraseSelection()
{
    const size_t a = std::min(m_anchor, m_caret), b = std::max(m_anchor, m_caret);
    m_text.erase(a, b - a);
    m_caret = m_anchor = a;
}

void TextEdit::insert(std::string_view utf8)
{
    eraseSelection();
    std::string add;
    for (char c : utf8)
        if (static_cast<u8>(c) >= 0x20 || static_cast<u8>(c) >= 0x80) add += c; // no control characters
    if (m_text.size() + add.size() > maxBytes)
    {
        add.resize(maxBytes - std::min(maxBytes, m_text.size()));
        while (!add.empty() && continuation(add.back())) add.pop_back();
        // A lead byte left without its continuation bytes is dropped too.
        if (!add.empty() && (static_cast<u8>(add.back()) & 0xC0) == 0xC0) add.pop_back();
    }
    m_text.insert(m_caret, add);
    m_caret = m_anchor = m_caret + add.size();
}

void TextEdit::backspace(bool word)
{
    if (hasSelection()) return eraseSelection();
    m_anchor = word ? prevWord(m_caret) : prevChar(m_caret);
    eraseSelection();
}

void TextEdit::del(bool word)
{
    if (hasSelection()) return eraseSelection();
    m_anchor = word ? nextWord(m_caret) : nextChar(m_caret);
    eraseSelection();
}

void TextEdit::left(bool select, bool word)
{
    if (!select && hasSelection())
        m_caret = std::min(m_caret, m_anchor);
    else
        m_caret = word ? prevWord(m_caret) : prevChar(m_caret);
    if (!select) m_anchor = m_caret;
}

void TextEdit::right(bool select, bool word)
{
    if (!select && hasSelection())
        m_caret = std::max(m_caret, m_anchor);
    else
        m_caret = word ? nextWord(m_caret) : nextChar(m_caret);
    if (!select) m_anchor = m_caret;
}

void TextEdit::home(bool select)
{
    m_caret = 0;
    if (!select) m_anchor = m_caret;
}

void TextEdit::end(bool select)
{
    m_caret = m_text.size();
    if (!select) m_anchor = m_caret;
}

void TextEdit::selectAll()
{
    m_anchor = 0;
    m_caret = m_text.size();
}

std::string TextEdit::cut()
{
    std::string s(selection());
    eraseSelection();
    return s;
}

} // namespace bq::ui
