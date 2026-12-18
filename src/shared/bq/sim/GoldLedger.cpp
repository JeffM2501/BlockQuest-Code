#include "bq/sim/GoldLedger.h"

#include <format>

namespace bq::sim
{

namespace
{

u64 sum(const std::map<std::string, u64, std::less<>>& m)
{
    u64 n = 0;
    for (const auto& [_, g] : m) n += g;
    return n;
}

std::string parts(const std::map<std::string, u64, std::less<>>& m)
{
    std::string out;
    for (const auto& [source, g] : m)
        if (g) out += std::format("{}{} {}", out.empty() ? "" : ", ", source, g);
    return out.empty() ? std::string() : " (" + out + ")";
}

void add(std::map<std::string, u64, std::less<>>& m, std::string_view source, u64 gold)
{
    auto it = m.find(source);
    if (it == m.end()) it = m.emplace(std::string(source), 0).first;
    it->second += gold;
}

} // namespace

u64 GoldLedger::Tally::madeTotal() const { return sum(made); }
u64 GoldLedger::Tally::sunkTotal() const { return sum(sunk); }

std::string GoldLedger::Tally::describe() const
{
    const u64 in = madeTotal(), out = sunkTotal();
    return std::format("made {}{}, sunk {}{}, net {}{}", in, parts(made), out, parts(sunk), in >= out ? "+" : "-", in >= out ? in - out : out - in);
}

void GoldLedger::made(std::string_view source, u64 gold)
{
    if (!gold) return;
    add(m_total.made, source, gold);
    add(m_hour.made, source, gold);
    m_secondMade += gold;
}

void GoldLedger::sunk(std::string_view sink, u64 gold)
{
    if (!gold) return;
    add(m_total.sunk, sink, gold);
    add(m_hour.sunk, sink, gold);
    m_secondSunk += gold;
}

void GoldLedger::endHour()
{
    m_lastHour = std::move(m_hour);
    m_hour = {};
}

std::pair<u64, u64> GoldLedger::takeSecond()
{
    const std::pair<u64, u64> out{m_secondMade, m_secondSunk};
    m_secondMade = m_secondSunk = 0;
    return out;
}

} // namespace bq::sim
