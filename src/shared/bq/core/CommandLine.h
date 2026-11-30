#pragma once
// Tiny "--key value" / "--key=value" / "--flag" parser shared by Server, Client and tools.
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace bq {

class CommandLine {
public:
    CommandLine() = default;
    CommandLine(int argc, char** argv);
    explicit CommandLine(const std::vector<std::string>& args);

    bool has(std::string_view key) const;
    std::optional<std::string> get(std::string_view key) const;
    std::string getOr(std::string_view key, std::string_view fallback) const;
    int getIntOr(std::string_view key, int fallback) const;
    const std::string& programPath() const { return m_program; }

private:
    void parse(const std::vector<std::string>& args);
    std::string m_program;
    std::unordered_map<std::string, std::string> m_values; // key without leading "--"
};

} // namespace bq
