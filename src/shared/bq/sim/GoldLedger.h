#pragma once
// Gold in and out (Stage 13 milestone 11; docs/SOCIAL.md#gold-in-and-out): the gold the server
// makes (loot, quests, selling to vendors, the Merchant Guild buying...) and sinks (vendors,
// repairs, fees, cuts, rent, postage...), by source. Gold moving between players (trades,
// letters, company purses, market sales less the cut) is neither.
#include "bq/core/Types.h"

#include <map>
#include <string>
#include <string_view>

namespace bq::sim
{

class GoldLedger
{
public:
    struct Tally
    {
        std::map<std::string, u64, std::less<>> made, sunk; // gold, by source
        u64 madeTotal() const;
        u64 sunkTotal() const;
        // "made 1200 (loot 800, quests 400), sunk 300 (vendors 300), net +900"
        std::string describe() const;
    };

    void made(std::string_view source, u64 gold);
    void sunk(std::string_view sink, u64 gold);

    const Tally& total() const { return m_total; } // since the server started
    const Tally& hour() const { return m_hour; }   // since the hour began
    const Tally& lastHour() const { return m_lastHour; }
    // Ends the hour: hour() becomes lastHour() and starts again.
    void endHour();
    // Gold made and sunk since the last call (the per-second stats).
    std::pair<u64, u64> takeSecond();

private:
    Tally m_total, m_hour, m_lastHour;
    u64 m_secondMade = 0, m_secondSunk = 0;
};

} // namespace bq::sim
