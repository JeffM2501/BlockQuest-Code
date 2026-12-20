#include "DiscordPresence.h"

#include "bq/core/Log.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstring>
#include <format>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace bq::client
{
namespace
{

constexpr uint32_t kOpHandshake = 0;
constexpr uint32_t kOpFrame = 1;
constexpr uint32_t kOpClose = 2;
constexpr uint32_t kOpPing = 3;
constexpr uint32_t kOpPong = 4;

constexpr double kReconnectIntervalSec = 15.0;
constexpr double kUpdateCooldownSec = 15.0; // Discord rate-limits activity updates
constexpr int kMaxPipeIndex = 9;
constexpr uint32_t kMaxFrameBytes = 64 * 1024;

#if defined(_WIN32)
HANDLE toHandle(void* p) { return reinterpret_cast<HANDLE>(p); }
#endif

int64_t currentUnixSeconds()
{
    using namespace std::chrono;
    return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

} // namespace

DiscordPresence::~DiscordPresence()
{
    shutdown();
}

void DiscordPresence::init(std::string appId)
{
    shutdown();
    if (appId.empty())
    {
        BQ_LOG_DEBUG("discord", "Rich Presence disabled (no --discord-app-id / BQ_DISCORD_APP_ID set)");
        return;
    }

#if !defined(_WIN32)
    (void)appId;
    BQ_LOG_DEBUG("discord", "Rich Presence IPC is Windows-only");
    return;
#else
    m_appId = std::move(appId);
    m_enabled = true;
    m_startTimestamp = currentUnixSeconds();
    m_nextConnectAttempt = 0.0;
    m_nextSendAllowed = 0.0;
    m_hasSentActivity = false;
    m_dirty = false;
    BQ_LOG_INFO("discord", "Rich Presence enabled (app id {})", m_appId);
#endif
}

void DiscordPresence::update(const DiscordActivity& activity, double now)
{
    if (!m_enabled) return;

#if defined(_WIN32)
    if (m_pending != activity || !m_hasSentActivity)
    {
        m_pending = activity;
        m_dirty = true;
    }

    if (!m_pipe)
    {
        if (now < m_nextConnectAttempt) return;
        m_nextConnectAttempt = now + kReconnectIntervalSec;
        if (!tryConnect()) return;
    }

    pumpIncoming();
    if (!m_pipe || !m_ready) return;

    if (m_dirty && (!m_hasSentActivity || (now >= m_nextSendAllowed && m_pending != m_lastSent)))
    {
        if (sendActivity(m_pending))
        {
            m_lastSent = m_pending;
            m_hasSentActivity = true;
            m_dirty = false;
            m_nextSendAllowed = now + kUpdateCooldownSec;
        }
        else
        {
            disconnect();
            m_nextConnectAttempt = now + kReconnectIntervalSec;
        }
    }
#else
    (void)activity;
    (void)now;
#endif
}

void DiscordPresence::shutdown()
{
#if defined(_WIN32)
    if (m_pipe)
    {
        sendFrame(kOpClose, "{}");
        disconnect();
    }
#endif
    m_enabled = false;
    m_ready = false;
    m_appId.clear();
    m_hasSentActivity = false;
    m_dirty = false;
}

bool DiscordPresence::tryConnect()
{
#if !defined(_WIN32)
    return false;
#else
    for (int i = 0; i <= kMaxPipeIndex; ++i)
    {
        const std::wstring pipeName = std::format(L"\\\\.\\pipe\\discord-ipc-{}", i);
        HANDLE h = CreateFileW(pipeName.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;

        m_pipe = h;
        m_ready = false;
        m_hasSentActivity = false;
        if (!sendHandshake())
        {
            disconnect();
            continue;
        }
        BQ_LOG_INFO("discord", "connected to Discord IPC pipe {}", i);
        return true;
    }
    return false;
#endif
}

void DiscordPresence::disconnect()
{
#if defined(_WIN32)
    if (m_pipe)
    {
        CloseHandle(toHandle(m_pipe));
        m_pipe = nullptr;
    }
#endif
    m_ready = false;
    m_hasSentActivity = false;
    m_dirty = true;
}

void DiscordPresence::pumpIncoming()
{
#if defined(_WIN32)
    HANDLE h = toHandle(m_pipe);
    for (int iter = 0; iter < 8; ++iter)
    {
        DWORD available = 0;
        if (!PeekNamedPipe(h, nullptr, 0, nullptr, &available, nullptr))
        {
            disconnect();
            return;
        }
        if (available < 8) return;

        uint32_t header[2] = {0, 0};
        DWORD readBytes = 0;
        if (!ReadFile(h, header, sizeof(header), &readBytes, nullptr) || readBytes != sizeof(header))
        {
            disconnect();
            return;
        }

        const uint32_t opcode = header[0];
        const uint32_t length = header[1];
        if (length > kMaxFrameBytes)
        {
            BQ_LOG_WARN("discord", "dropping oversized IPC frame ({} bytes)", length);
            disconnect();
            return;
        }

        std::string payload(length, '\0');
        DWORD totalRead = 0;
        while (totalRead < length)
        {
            DWORD chunk = 0;
            if (!ReadFile(h, payload.data() + totalRead, length - totalRead, &chunk, nullptr) || chunk == 0)
            {
                disconnect();
                return;
            }
            totalRead += chunk;
        }

        if (opcode == kOpClose)
        {
            BQ_LOG_INFO("discord", "Discord closed IPC connection");
            disconnect();
            return;
        }
        if (opcode == kOpPing)
        {
            if (!sendFrame(kOpPong, payload))
            {
                disconnect();
                return;
            }
            continue;
        }
        if (opcode == kOpFrame)
        {
            const auto doc = nlohmann::json::parse(payload, nullptr, false);
            if (doc.is_discarded()) continue;

            const auto evt = doc.value("evt", "");
            if (evt == "READY")
            {
                m_ready = true;
                m_dirty = true;
                BQ_LOG_INFO("discord", "Rich Presence ready");
            }
            else if (evt == "ERROR")
            {
                BQ_LOG_WARN("discord", "Discord RPC error: {}", payload);
            }
        }
    }
#endif
}

bool DiscordPresence::sendFrame(uint32_t opcode, const std::string& json)
{
#if !defined(_WIN32)
    (void)opcode;
    (void)json;
    return false;
#else
    if (!m_pipe) return false;
    const uint32_t length = static_cast<uint32_t>(json.size());
    std::vector<char> packet(8 + length);
    std::memcpy(packet.data(), &opcode, sizeof(opcode));
    std::memcpy(packet.data() + 4, &length, sizeof(length));
    if (length > 0) std::memcpy(packet.data() + 8, json.data(), length);

    DWORD written = 0;
    const BOOL ok = WriteFile(toHandle(m_pipe), packet.data(), static_cast<DWORD>(packet.size()), &written, nullptr);
    return ok && written == static_cast<DWORD>(packet.size());
#endif
}

bool DiscordPresence::sendHandshake()
{
    nlohmann::json msg = {
        {"v", 1},
        {"client_id", m_appId},
    };
    return sendFrame(kOpHandshake, msg.dump());
}

bool DiscordPresence::sendActivity(const DiscordActivity& activity)
{
    nlohmann::json act = {
        {"timestamps", {{"start", m_startTimestamp}}},
    };
    if (!activity.details.empty()) act["details"] = activity.details;
    if (!activity.state.empty()) act["state"] = activity.state;
    if (!activity.largeImage.empty())
    {
        act["assets"] = {
            {"large_image", activity.largeImage},
            {"large_text", activity.largeText},
        };
    }
    if (activity.partySize > 0 && activity.partyMax >= activity.partySize)
    {
        act["party"] = {
            {"id", activity.partyId.empty() ? "bq-party" : activity.partyId},
            {"size", {activity.partySize, activity.partyMax}},
        };
    }

#if defined(_WIN32)
    const uint32_t pid = static_cast<uint32_t>(GetCurrentProcessId());
#else
    const uint32_t pid = 0;
#endif

    nlohmann::json msg = {
        {"cmd", "SET_ACTIVITY"},
        {"args", {
            {"pid", pid},
            {"activity", std::move(act)},
        }},
        {"nonce", makeNonce()},
    };
    return sendFrame(kOpFrame, msg.dump());
}

std::string DiscordPresence::makeNonce()
{
    return std::format("bq-{}", m_nonceCounter++);
}

} // namespace bq::client
