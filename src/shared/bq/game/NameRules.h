#pragma once
// Names players may not take (Stage 16 milestone 11; docs/MODERATION.md#names): the staff's, the
// NPCs' and those with a word from a list. assets:/data/names/blocked.txt is the list both sides
// ship; a server adds its own from blocked_names.txt in its data folder.
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace bq
{

class NameRules
{
public:
    // One word a line: `word` blocks it as a whole word of a name, `*part*` anywhere in it.
    // Blank lines and lines starting with # are skipped.
    void addBlocked(std::string_view text);
    void reserve(std::string_view name); // an NPC's: nobody may have exactly this name

    // Digits and signs standing in for letters, separators between them and drawn-out letters
    // don't hide a word.
    bool blocked(std::string_view name) const;
    bool reserved(std::string_view name) const; // an NPC's name, or one that poses as staff

    size_t blockedCount() const { return m_words.size() + m_parts.size(); }

private:
    std::unordered_set<std::string> m_words, m_npcs;
    std::vector<std::string> m_parts;
};

} // namespace bq
