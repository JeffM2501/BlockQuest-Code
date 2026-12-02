#pragma once
// SHA-256 (FIPS 180-4), for hashing account keys (ADR-0023). Not used on hot paths.
#include "bq/core/Types.h"

#include <array>
#include <span>
#include <string>

namespace bq
{

using Sha256Digest = std::array<u8, 32>;

Sha256Digest sha256(std::span<const u8> data);
std::string toHex(std::span<const u8> data);

// Bytes from the operating system's secure random source (BCryptGenRandom / getrandom).
// False if the source failed.
bool secureRandomBytes(std::span<u8> out);

} // namespace bq
