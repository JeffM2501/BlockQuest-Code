#pragma once
// The encrypted game session (Stage 16, ADR-0031), over Monocypher.
// - Each server has a long-lived identity key (EdDSA) and signs every key exchange with it.
// - Each connection makes fresh X25519 keys; both ends derive one key per direction.
// - Every packet after the exchange is sealed with XChaCha20-Poly1305 and a counter per channel,
//   checked against a window so a replayed or forged packet is dropped.
#include "bq/core/Types.h"

#include <array>
#include <bitset>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace bq::net::crypto
{

inline constexpr size_t kKeySize = 32;
inline constexpr size_t kSignatureSize = 64;
inline constexpr size_t kMacSize = 16;
inline constexpr size_t kCounterSize = 8;
// Bytes a sealed packet adds: the counter and the authentication tag.
inline constexpr size_t kSealOverhead = kCounterSize + kMacSize;
// Channels one session can carry (ENet channels; the game uses 3).
inline constexpr size_t kMaxChannels = 8;
// How far behind the newest packet on a channel an older one may still arrive.
inline constexpr size_t kReplayWindow = 1024;

using Key = std::array<u8, kKeySize>;
using Signature = std::array<u8, kSignatureSize>;

// A server's long-lived identity (EdDSA with BLAKE2b, Monocypher's own signatures).
struct IdentityKey
{
    std::array<u8, 64> secret{};
    Key publicKey{};
};

// A connection's one-use X25519 key pair.
struct EphemeralKey
{
    Key secret{};
    Key publicKey{};
};

struct SessionKeys
{
    Key send{};
    Key receive{};
};

bool generateIdentity(IdentityKey& out);
// Reads the 32-byte seed from `file`, or makes one and writes it there. False if it could not
// read, make or save one (the server then refuses to start).
bool loadOrCreateIdentity(const std::filesystem::path& file, IdentityKey& out, bool* created = nullptr);
bool generateEphemeral(EphemeralKey& out);

// What the server signs: the protocol version, both one-use keys and its identity, so a
// signature can't be replayed into another connection.
std::vector<u8> exchangeTranscript(u32 protocolVersion, const Key& clientEphemeral, const Key& serverEphemeral,
    const Key& serverIdentity);
Signature sign(const IdentityKey& key, std::span<const u8> message);
bool verify(const Key& publicKey, const Signature& signature, std::span<const u8> message);

// Both ends get the same two keys (client to server, server to client) and take them by role.
// Nullopt if the other side's key gives no shared secret (a small-order point).
std::optional<SessionKeys> deriveSessionKeys(const EphemeralKey& mine, const Key& theirs, const Key& clientEphemeral,
    const Key& serverEphemeral, bool isClient);

// Short form of a public key for people to compare: "1a2b-3c4d-5e6f-7a8b".
std::string fingerprint(const Key& publicKey);
std::string keyToHex(const Key& key);
std::optional<Key> keyFromHex(std::string_view hex);

// One session's sealing and opening, after the exchange.
class SecureChannel
{
public:
    SecureChannel() = default;
    ~SecureChannel();
    SecureChannel(const SecureChannel&) = delete;
    SecureChannel& operator=(const SecureChannel&) = delete;
    SecureChannel(SecureChannel&& other) noexcept;
    SecureChannel& operator=(SecureChannel&& other) noexcept;

    void start(const SessionKeys& keys);
    bool ready() const { return m_ready; }

    // `out` must hold plain.size() + kSealOverhead bytes.
    void seal(u8 channel, std::span<const u8> plain, std::span<u8> out);
    std::vector<u8> seal(u8 channel, std::span<const u8> plain);
    // False (and `out` untouched) if the packet is forged, damaged, replayed, too old, or on a
    // channel out of range.
    bool open(u8 channel, std::span<const u8> sealed, std::vector<u8>& out);

    u64 sealedCount() const { return m_sealed; }
    u64 droppedCount() const { return m_dropped; }

private:
    struct Window
    {
        u64 highest = 0;
        std::bitset<kReplayWindow> seen; // bit i = counter (highest - i) arrived
    };
    void wipe();

    bool m_ready = false;
    Key m_send{}, m_receive{};
    std::array<u64, kMaxChannels> m_sendCounter{};
    std::array<Window, kMaxChannels> m_window{};
    u64 m_sealed = 0, m_dropped = 0;
};

// Servers this client has seen, by "host:port", for trust on first use (like SSH's
// known_hosts). One line each: "host:port hexkey".
class KnownServers
{
public:
    enum class Result { Known, New, Changed };
    explicit KnownServers(std::filesystem::path file) : m_file(std::move(file)) {}
    // Known: the key matches. New: never seen (remembered when `remember`). Changed: another key
    // is on file (left as it is).
    Result check(const std::string& hostPort, const Key& key, bool remember = true);
    std::optional<Key> find(const std::string& hostPort) const;
    const std::filesystem::path& file() const { return m_file; }

private:
    std::filesystem::path m_file;
};

} // namespace bq::net::crypto
