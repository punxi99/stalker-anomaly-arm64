// Anomaly Coop — the platform crypto primitives of the session: random bytes and SHA-256.
// SEC-01: the Windows path (BCryptGenRandom / BCrypt SHA-256, coop_session.cpp L66–69, L3221–3253)
// stays in coop_session.cpp under #ifdef _WIN32, unchanged; this pair is the non-Windows path.
// The contract is the b73 one: bool, false on any failure, `out` left zeroed on failure, and no
// copy of the key material survives the call (the block that carried it is wiped).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace coop::platform
{
// True when `size` random bytes were written to `out` (SecRandomCopyBytes on macOS,
// Security.framework). False on any failure: the caller falls back to mixing time and addresses
// (generate_player_key), exactly as it did with a BCrypt refusal.
bool random_bytes(void* out, size_t size);

// SHA-256 of `data` into `out` (32 bytes, CommonCrypto). False with `out` zeroed on any failure:
// the caller treats an all-zero digest as "no digest" (key_digest_hex). The input goes through a
// stack block wiped after every step — it carries the 128-bit player key; only the digest is kept
// anywhere (coop_session.h:419–421).
bool sha256(const void* data, size_t size, std::array<uint8_t, 32>& out);
} // namespace coop::platform
