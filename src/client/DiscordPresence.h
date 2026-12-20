#pragma once
#include <cstdint>
#include <string>

namespace bq::client
{

// Snapshot of client state shown in Discord Rich Presence.
struct DiscordActivity
{
    std::string details; // top line (e.g. "Exploring the World", "In Ironpeak Crypt")
    std::string state;   // bottom line (e.g. "Level 12 Ranger")
    std::string largeImage = "blockquest";
    std::string largeText = "BlockQuest";
    std::string partyId;
    int partySize = 0; // 0 = omit party info
    int partyMax = 0;

    bool operator==(const DiscordActivity& o) const = default;
};

// Lightweight Windows named-pipe IPC client for Discord Rich Presence.
// Uses no external SDK beyond nlohmann/json (already vendored). Fails silently
// when Discord is not running and never blocks the game loop.
class DiscordPresence
{
public:
    DiscordPresence() = default;
    ~DiscordPresence();

    DiscordPresence(const DiscordPresence&) = delete;
    DiscordPresence& operator=(const DiscordPresence&) = delete;

    // Enables Rich Presence for the given Discord Developer Portal Application ID.
    // If appId is empty, stays disabled cleanly.
    void init(std::string appId);

    // Call once per frame (or periodically) with monotonic seconds `now`.
    // Reconnects if Discord starts later, drains incoming IPC frames, and sends
    // throttled SET_ACTIVITY updates when the activity changes.
    void update(const DiscordActivity& activity, double now);

    void shutdown();

    bool enabled() const { return m_enabled; }
    bool connected() const { return m_ready; }

private:
    bool tryConnect();
    void disconnect();
    void pumpIncoming();
    bool sendFrame(uint32_t opcode, const std::string& json);
    bool sendHandshake();
    bool sendActivity(const DiscordActivity& activity);
    std::string makeNonce();

    bool m_enabled = false;
    bool m_ready = false;
    std::string m_appId;
    void* m_pipe = nullptr; // HANDLE (kept void* to avoid including <windows.h> here)
    int64_t m_startTimestamp = 0;
    double m_nextConnectAttempt = 0.0;
    double m_nextSendAllowed = 0.0;
    bool m_hasSentActivity = false;
    DiscordActivity m_pending;
    DiscordActivity m_lastSent;
    bool m_dirty = false;
    uint32_t m_nonceCounter = 1;
};

} // namespace bq::client
