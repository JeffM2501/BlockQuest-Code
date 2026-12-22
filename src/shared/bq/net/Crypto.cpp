#include "bq/net/Crypto.h"

#include "bq/core/Log.h"
#include "bq/core/Sha256.h"

#include <monocypher.h>

#include <cstring>
#include <format>
#include <fstream>
#include <sstream>

namespace bq::net::crypto
{
namespace
{
constexpr char kTranscriptTag[] = "BlockQuest key exchange 1";
constexpr char kSessionTag[] = "BlockQuest session keys 1";

void makeNonce(u64 counter, u8 channel, u8 (&nonce)[24])
{
    std::memset(nonce, 0, sizeof(nonce));
    for (int i = 0; i < 8; ++i) nonce[i] = static_cast<u8>(counter >> (8 * i));
    nonce[8] = channel;
}

void identityFromSeed(std::array<u8, 32> seed, IdentityKey& out)
{
    crypto_eddsa_key_pair(out.secret.data(), out.publicKey.data(), seed.data()); // wipes the seed
}
} // namespace

bool generateIdentity(IdentityKey& out)
{
    std::array<u8, 32> seed{};
    if (!secureRandomBytes(seed)) return false;
    identityFromSeed(seed, out);
    crypto_wipe(seed.data(), seed.size());
    return true;
}

bool loadOrCreateIdentity(const std::filesystem::path& file, IdentityKey& out, bool* created)
{
    if (created) *created = false;
    std::array<u8, 32> seed{};
    if (std::ifstream f(file, std::ios::binary); f)
    {
        f.read(reinterpret_cast<char*>(seed.data()), static_cast<std::streamsize>(seed.size()));
        if (f.gcount() != static_cast<std::streamsize>(seed.size()))
        {
            BQ_LOG_ERROR("net", "server identity key {} is damaged (expected {} bytes)", file.generic_string(), seed.size());
            return false;
        }
        identityFromSeed(seed, out);
        crypto_wipe(seed.data(), seed.size());
        return true;
    }
    if (!secureRandomBytes(seed)) return false;
    std::error_code ec;
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
    {
        std::ofstream o(file, std::ios::binary | std::ios::trunc);
        o.write(reinterpret_cast<const char*>(seed.data()), static_cast<std::streamsize>(seed.size()));
        if (!o)
        {
            BQ_LOG_ERROR("net", "could not save the server identity key to {}", file.generic_string());
            crypto_wipe(seed.data(), seed.size());
            return false;
        }
    }
    identityFromSeed(seed, out);
    crypto_wipe(seed.data(), seed.size());
    if (created) *created = true;
    return true;
}

bool generateEphemeral(EphemeralKey& out)
{
    if (!secureRandomBytes(out.secret)) return false;
    crypto_x25519_public_key(out.publicKey.data(), out.secret.data());
    return true;
}

std::vector<u8> exchangeTranscript(u32 protocolVersion, const Key& clientEphemeral, const Key& serverEphemeral,
    const Key& serverIdentity)
{
    std::vector<u8> t(kTranscriptTag, kTranscriptTag + sizeof(kTranscriptTag) - 1);
    for (int i = 0; i < 4; ++i) t.push_back(static_cast<u8>(protocolVersion >> (8 * i)));
    t.insert(t.end(), clientEphemeral.begin(), clientEphemeral.end());
    t.insert(t.end(), serverEphemeral.begin(), serverEphemeral.end());
    t.insert(t.end(), serverIdentity.begin(), serverIdentity.end());
    return t;
}

Signature sign(const IdentityKey& key, std::span<const u8> message)
{
    Signature s{};
    crypto_eddsa_sign(s.data(), key.secret.data(), message.data(), message.size());
    return s;
}

bool verify(const Key& publicKey, const Signature& signature, std::span<const u8> message)
{
    return crypto_eddsa_check(signature.data(), publicKey.data(), message.data(), message.size()) == 0;
}

std::optional<SessionKeys> deriveSessionKeys(const EphemeralKey& mine, const Key& theirs, const Key& clientEphemeral,
    const Key& serverEphemeral, bool isClient)
{
    std::array<u8, 32> shared{};
    crypto_x25519(shared.data(), mine.secret.data(), theirs.data());
    const std::array<u8, 32> zero{};
    if (crypto_verify32(shared.data(), zero.data()) == 0) return std::nullopt;

    std::vector<u8> info(kSessionTag, kSessionTag + sizeof(kSessionTag) - 1);
    info.insert(info.end(), clientEphemeral.begin(), clientEphemeral.end());
    info.insert(info.end(), serverEphemeral.begin(), serverEphemeral.end());
    std::array<u8, 64> both{};
    crypto_blake2b_keyed(both.data(), both.size(), shared.data(), shared.size(), info.data(), info.size());
    crypto_wipe(shared.data(), shared.size());

    SessionKeys k;
    Key toServer{}, toClient{};
    std::memcpy(toServer.data(), both.data(), 32);
    std::memcpy(toClient.data(), both.data() + 32, 32);
    crypto_wipe(both.data(), both.size());
    k.send = isClient ? toServer : toClient;
    k.receive = isClient ? toClient : toServer;
    crypto_wipe(toServer.data(), toServer.size());
    crypto_wipe(toClient.data(), toClient.size());
    return k;
}

std::string fingerprint(const Key& publicKey)
{
    std::array<u8, 8> h{};
    crypto_blake2b(h.data(), h.size(), publicKey.data(), publicKey.size());
    const std::string hex = toHex(h);
    return std::format("{}-{}-{}-{}", hex.substr(0, 4), hex.substr(4, 4), hex.substr(8, 4), hex.substr(12, 4));
}

std::string keyToHex(const Key& key) { return toHex(key); }

std::optional<Key> keyFromHex(std::string_view hex)
{
    if (hex.size() != kKeySize * 2) return std::nullopt;
    Key k{};
    const auto nibble = [](char c) -> int
    {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < kKeySize; ++i)
    {
        const int hi = nibble(hex[2 * i]), lo = nibble(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return std::nullopt;
        k[i] = static_cast<u8>(hi * 16 + lo);
    }
    return k;
}

// --- SecureChannel ---

SecureChannel::~SecureChannel() { wipe(); }

SecureChannel::SecureChannel(SecureChannel&& other) noexcept { *this = std::move(other); }

SecureChannel& SecureChannel::operator=(SecureChannel&& other) noexcept
{
    if (this == &other) return *this;
    m_ready = other.m_ready;
    m_send = other.m_send;
    m_receive = other.m_receive;
    m_sendCounter = other.m_sendCounter;
    m_window = other.m_window;
    m_sealed = other.m_sealed;
    m_dropped = other.m_dropped;
    other.wipe();
    return *this;
}

void SecureChannel::wipe()
{
    crypto_wipe(m_send.data(), m_send.size());
    crypto_wipe(m_receive.data(), m_receive.size());
    m_ready = false;
}

void SecureChannel::start(const SessionKeys& keys)
{
    m_send = keys.send;
    m_receive = keys.receive;
    m_sendCounter = {};
    m_window = {};
    m_ready = true;
}

void SecureChannel::seal(u8 channel, std::span<const u8> plain, std::span<u8> out)
{
    // Callers check the channel; an out-of-range one is a programming error.
    const u8 ch = channel < kMaxChannels ? channel : 0;
    const u64 counter = ++m_sendCounter[ch];
    u8 nonce[24];
    makeNonce(counter, ch, nonce);
    for (int i = 0; i < 8; ++i) out[static_cast<size_t>(i)] = static_cast<u8>(counter >> (8 * i));
    crypto_aead_lock(out.data() + kSealOverhead, out.data() + kCounterSize, m_send.data(), nonce, nullptr, 0,
        plain.data(), plain.size());
    ++m_sealed;
}

std::vector<u8> SecureChannel::seal(u8 channel, std::span<const u8> plain)
{
    std::vector<u8> out(plain.size() + kSealOverhead);
    seal(channel, plain, out);
    return out;
}

bool SecureChannel::open(u8 channel, std::span<const u8> sealed, std::vector<u8>& out)
{
    if (!m_ready || channel >= kMaxChannels || sealed.size() < kSealOverhead)
    {
        ++m_dropped;
        return false;
    }
    u64 counter = 0;
    for (int i = 0; i < 8; ++i) counter |= static_cast<u64>(sealed[static_cast<size_t>(i)]) << (8 * i);
    Window& w = m_window[channel];
    // Cheap checks before the decryption: never-used counter 0, too old, already seen.
    if (counter == 0 || (counter <= w.highest && (w.highest - counter >= kReplayWindow || w.seen[w.highest - counter])))
    {
        ++m_dropped;
        return false;
    }
    u8 nonce[24];
    makeNonce(counter, channel, nonce);
    std::vector<u8> plain(sealed.size() - kSealOverhead);
    if (crypto_aead_unlock(plain.data(), sealed.data() + kCounterSize, m_receive.data(), nonce, nullptr, 0,
            sealed.data() + kSealOverhead, plain.size()) != 0)
    {
        ++m_dropped;
        return false;
    }
    // Authentic: only now move the window.
    if (counter > w.highest)
    {
        const u64 shift = counter - w.highest;
        if (shift >= kReplayWindow) w.seen.reset();
        else w.seen <<= static_cast<size_t>(shift);
        w.seen.set(0);
        w.highest = counter;
    }
    else
    {
        w.seen.set(static_cast<size_t>(w.highest - counter));
    }
    out = std::move(plain);
    return true;
}

// --- KnownServers ---

std::optional<Key> KnownServers::find(const std::string& hostPort) const
{
    std::ifstream f(m_file);
    std::string line;
    while (std::getline(f, line))
    {
        std::istringstream ss(line);
        std::string who, hex;
        if (!(ss >> who >> hex) || who != hostPort) continue;
        if (auto k = keyFromHex(hex)) return k;
    }
    return std::nullopt;
}

KnownServers::Result KnownServers::check(const std::string& hostPort, const Key& key, bool remember)
{
    if (const auto known = find(hostPort))
        return crypto_verify32(known->data(), key.data()) == 0 ? Result::Known : Result::Changed;
    if (remember)
    {
        std::error_code ec;
        if (m_file.has_parent_path()) std::filesystem::create_directories(m_file.parent_path(), ec);
        std::ofstream o(m_file, std::ios::app);
        o << hostPort << ' ' << keyToHex(key) << '\n';
        if (!o) BQ_LOG_WARN("net", "could not remember the server key in {}", m_file.generic_string());
    }
    return Result::New;
}

} // namespace bq::net::crypto
