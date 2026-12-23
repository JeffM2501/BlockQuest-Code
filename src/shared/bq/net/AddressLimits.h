#pragma once
// How often an address may do something (Stage 16 milestone 11; docs/MODERATION.md#limits).
#include "bq/core/Types.h"

#include <deque>
#include <string>
#include <string_view>
#include <unordered_map>

namespace bq::net
{

bool isLoopback(std::string_view address);

// At most `limit` times in any `window` seconds, per key. Keeps only what is recent.
class RateWindow
{
public:
    RateWindow(u32 limit = 0, double window = 60.0) : m_limit(limit), m_window(window) {} // 0: no limit
    bool full(const std::string& key, double now);
    void add(const std::string& key, double now);
    void clear(const std::string& key) { m_at.erase(key); }
    size_t keys() const { return m_at.size(); }

private:
    u32 m_limit;
    double m_window;
    double m_sweepAt = 0.0;
    std::unordered_map<std::string, std::deque<double>> m_at;
};

} // namespace bq::net
