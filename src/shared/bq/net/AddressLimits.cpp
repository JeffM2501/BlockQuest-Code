#include "bq/net/AddressLimits.h"

namespace bq::net
{

bool isLoopback(std::string_view address) { return address.starts_with("127.") || address == "::1"; }

bool RateWindow::full(const std::string& key, double now)
{
    if (m_limit == 0) return false;
    const auto it = m_at.find(key);
    if (it == m_at.end()) return false;
    while (!it->second.empty() && it->second.front() <= now - m_window) it->second.pop_front();
    if (it->second.empty())
    {
        m_at.erase(it);
        return false;
    }
    return it->second.size() >= m_limit;
}

void RateWindow::add(const std::string& key, double now)
{
    if (m_limit == 0) return;
    if (now >= m_sweepAt) // addresses that never came back
    {
        m_sweepAt = now + m_window;
        std::erase_if(m_at, [&](const auto& kv)
        { return kv.second.back() <= now - m_window; });
    }
    auto& at = m_at[key];
    at.push_back(now);
    if (at.size() > m_limit) at.pop_front();
}

} // namespace bq::net
