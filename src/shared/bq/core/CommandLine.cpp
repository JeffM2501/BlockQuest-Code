#include "bq/core/CommandLine.h"

#include <charconv>

namespace bq
{

CommandLine::CommandLine(int argc, char** argv)
{
    std::vector<std::string> args;
    for (int i = 0; i < argc; ++i) args.emplace_back(argv[i]);
    parse(args);
}

CommandLine::CommandLine(const std::vector<std::string>& args) { parse(args); }

void CommandLine::parse(const std::vector<std::string>& args)
{
    if (args.empty()) return;
    m_program = args[0];
    for (size_t i = 1; i < args.size(); ++i)
    {
        const std::string& a = args[i];
        if (a.rfind("--", 0) != 0) continue;
        std::string key = a.substr(2);
        std::string value;
        if (auto eq = key.find('='); eq != std::string::npos)
        {
            value = key.substr(eq + 1);
            key = key.substr(0, eq);
        }
        else if (i + 1 < args.size() && args[i + 1].rfind("--", 0) != 0)
        {
            value = args[++i];
        }
        m_values[key] = value;
    }
}

bool CommandLine::has(std::string_view key) const { return m_values.contains(std::string(key)); }

std::optional<std::string> CommandLine::get(std::string_view key) const
{
    auto it = m_values.find(std::string(key));
    if (it == m_values.end()) return std::nullopt;
    return it->second;
}

std::string CommandLine::getOr(std::string_view key, std::string_view fallback) const
{
    auto v = get(key);
    return v && !v->empty() ? *v : std::string(fallback);
}

int CommandLine::getIntOr(std::string_view key, int fallback) const
{
    auto v = get(key);
    if (!v) return fallback;
    int out = fallback;
    auto [ptr, ec] = std::from_chars(v->data(), v->data() + v->size(), out);
    return ec == std::errc{} ? out : fallback;
}

} // namespace bq
