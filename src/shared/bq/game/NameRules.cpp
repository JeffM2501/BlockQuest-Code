#include "bq/game/NameRules.h"

#include <algorithm>
#include <array>

namespace bq
{
namespace
{

constexpr std::array<std::string_view, 9> kStaff{"gm", "admin", "administrator", "mod", "moderator", "gamemaster", "staff", "server", "system"};

char lowered(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
bool separator(char c) { return c == ' ' || c == '-' || c == '_' || c == '.' || c == '\''; }

char letterFor(char c)
{
    switch (c)
    {
        case '0': return 'o';
        case '1': return 'i';
        case '3': return 'e';
        case '4': return 'a';
        case '5': return 's';
        case '7': return 't';
        case '8': return 'b';
        case '@': return 'a';
        case '$': return 's';
        default: return lowered(c);
    }
}

// "fuuuck" -> "fuck": runs of three or more become one letter.
std::string shortened(const std::string& s)
{
    std::string out;
    for (size_t i = 0; i < s.size();)
    {
        size_t end = i;
        while (end < s.size() && s[end] == s[i]) ++end;
        out.append(end - i >= 3 ? 1 : end - i, s[i]);
        i = end;
    }
    return out;
}

// Every way of reading a name: its words, and all of it run together (last in each group), with
// digits as letters and without them.
std::vector<std::vector<std::string>> readings(std::string_view name)
{
    std::vector<std::vector<std::string>> out;
    for (const bool digitsAsLetters : {true, false})
    {
        std::vector<std::string> words(1);
        std::string whole;
        for (const char c : name)
        {
            if (separator(c))
            {
                if (!words.back().empty()) words.emplace_back();
                continue;
            }
            if (!digitsAsLetters && c >= '0' && c <= '9') continue;
            const char l = digitsAsLetters ? letterFor(c) : lowered(c);
            words.back() += l;
            whole += l;
        }
        if (words.back().empty()) words.pop_back();
        words.push_back(whole);
        std::vector<std::string> tight;
        for (const auto& w : words) tight.push_back(shortened(w));
        out.push_back(std::move(words));
        out.push_back(std::move(tight));
    }
    return out;
}

std::string joined(std::string_view name)
{
    std::string out;
    for (const char c : name)
        if (!separator(c)) out += lowered(c);
    return out;
}

} // namespace

void NameRules::addBlocked(std::string_view text)
{
    while (!text.empty())
    {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        while (!line.empty() && static_cast<unsigned char>(line.back()) <= ' ') line.remove_suffix(1);
        while (!line.empty() && static_cast<unsigned char>(line.front()) <= ' ') line.remove_prefix(1);
        if (line.empty() || line.front() == '#') continue;
        const bool part = line.size() > 2 && line.front() == '*' && line.back() == '*';
        const std::string word = joined(part ? line.substr(1, line.size() - 2) : line);
        if (word.empty()) continue;
        if (!part) m_words.insert(word);
        else if (std::find(m_parts.begin(), m_parts.end(), word) == m_parts.end()) m_parts.push_back(word);
    }
}

void NameRules::reserve(std::string_view name)
{
    if (std::string n = joined(name); !n.empty()) m_npcs.insert(std::move(n));
}

bool NameRules::blocked(std::string_view name) const
{
    for (const auto& words : readings(name))
    {
        for (const auto& w : words)
            if (m_words.contains(w)) return true;
        for (const auto& p : m_parts)
            if (words.back().find(p) != std::string::npos) return true;
    }
    return false;
}

bool NameRules::reserved(std::string_view name) const
{
    if (m_npcs.contains(joined(name))) return true;
    if (name.starts_with("GM")) return true; // "GMBob"
    for (const auto& words : readings(name))
        for (const auto& w : words)
        {
            if (std::find(kStaff.begin(), kStaff.end(), w) != kStaff.end()) return true;
            for (const std::string_view s : {"admin", "moderator", "gamemaster"})
                if (w.starts_with(s) || w.ends_with(s)) return true; // "AdminJoe"
        }
    return false;
}

} // namespace bq
