#pragma once
// Client side of a realm change (Stage 5; docs/NETCODE.md "Realms").
//
// The server sends RealmChange on both reliable channels that carry world traffic: Control
// (entity spawns, combat) and Stream (columns, block edits). ENet orders messages within a
// channel but not across channels, so after the first copy arrives (and the client has reset its
// world), the other channel may still deliver traffic from the old realm until its own copy turns
// up. The gate drops world / entity messages on that channel until then, and snapshots from
// before the change's tick. Everything else (inventory, chat, character state) always passes.
#include "bq/net/DungeonMessages.h"
#include "bq/net/Protocol.h"

#include <optional>
#include <span>

namespace bq::net
{

class RealmGate
{
public:
    enum class Verdict { Process, Drop, NewRealm, Duplicate };

    // `change` is filled for NewRealm.
    Verdict filter(Channel channel, MessageType type, std::span<const u8> data, std::optional<RealmChange>& change)
    {
        if (type == MessageType::RealmChange)
        {
            auto rc = decodeRealmChange(data);
            if (!rc) return Verdict::Drop;
            if (rc->realm != m_realm)
            {
                m_realm = rc->realm;
                m_tick = rc->tick;
                m_waitControl = channel != Channel::Control;
                m_waitStream = channel != Channel::Stream;
                change = std::move(rc);
                return Verdict::NewRealm;
            }
            if (channel == Channel::Control) m_waitControl = false;
            if (channel == Channel::Stream) m_waitStream = false;
            return Verdict::Duplicate;
        }
        if (channel == Channel::Stream && m_waitStream && worldType(type)) return Verdict::Drop;
        if (channel == Channel::Control && m_waitControl && entityType(type)) return Verdict::Drop;
        return Verdict::Process;
    }
    // Snapshots are unreliable and unordered against the reliable channels: ignore old ones.
    bool staleSnapshot(u32 serverTick) const { return serverTick < m_tick; }
    u32 realm() const { return m_realm; }
    void reset() { *this = RealmGate{}; }

private:
    static bool worldType(MessageType t)
    {
        return t == MessageType::ColumnInfo || t == MessageType::ChunkData || t == MessageType::ColumnUnload || t == MessageType::BlockUpdate;
    }
    static bool entityType(MessageType t)
    {
        switch (t)
        {
            case MessageType::EntitySpawn:
            case MessageType::EntityDespawn:
            case MessageType::EntityAppearance:
            case MessageType::ServerCorrection:
            case MessageType::StatusUpdate:
            case MessageType::CastEvent:
            case MessageType::CombatEvents:
            case MessageType::ProjectileSpawn:
            case MessageType::ProjectileEnd:
            case MessageType::EncounterState:
            case MessageType::CreatureYell:
            case MessageType::DebugPath: return true;
            default: return false;
        }
    }
    u32 m_realm = 0;
    u32 m_tick = 0;
    bool m_waitControl = false, m_waitStream = false;
};

} // namespace bq::net
