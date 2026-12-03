#pragma once
// The editing model behind a text input (Stage 6B): UTF-8 text with a caret and a selection.
// Positions are byte offsets that always sit on character boundaries.
#include "bq/core/Types.h"

#include <string>
#include <string_view>

namespace bq::ui
{

class TextEdit
{
public:
    size_t maxBytes = 200;

    const std::string& text() const { return m_text; }
    void setText(std::string_view t);
    size_t caret() const { return m_caret; }
    bool hasSelection() const { return m_anchor != m_caret; }
    std::string_view selection() const;
    size_t selectionStart() const { return m_anchor < m_caret ? m_anchor : m_caret; }

    void insert(std::string_view utf8); // replaces the selection; stops at maxBytes
    void backspace(bool word = false);
    void del(bool word = false);
    void left(bool select, bool word = false);
    void right(bool select, bool word = false);
    void home(bool select);
    void end(bool select);
    void selectAll();
    std::string cut();

private:
    size_t prevChar(size_t i) const;
    size_t nextChar(size_t i) const;
    size_t prevWord(size_t i) const;
    size_t nextWord(size_t i) const;
    void eraseSelection();

    std::string m_text;
    size_t m_caret = 0, m_anchor = 0;
};

} // namespace bq::ui
