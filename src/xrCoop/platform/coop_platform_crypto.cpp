// Anomaly Coop — the macOS implementation of the platform crypto primitives (SEC-01):
// SecRandomCopyBytes (Security.framework) for random bytes, CommonCrypto CC_SHA256 for the digest.
// The bool contract, the zeroed output on failure and the wiped key block are the b73 ones
// (the BCrypt versions in coop_session.cpp, see docs/m0-platform-deps.md §3).
#include "coop_platform_crypto.h"

#if defined(__APPLE__)

#define __STDC_WANT_LIB_EXT1__ 1
#include <CommonCrypto/CommonDigest.h>
#include <Security/SecRandom.h>
#include <cstring>

namespace coop::platform
{
namespace
{
// The macOS SecureZeroMemory: the wipe the optimizer may not remove. memset_s (C11 Annex K) is
// preferred, but recent Apple SDKs stopped declaring it in <cstring>; when unavailable (or on any
// other platform), fall back to the volatile-store loop, which the compiler is not allowed to elide.
void wipe(void* p, size_t n)
{
#if defined(__STDC_LIB_EXT1__)
	memset_s(p, n, 0, n);
#else
	volatile uint8_t* v = static_cast<volatile uint8_t*>(p);
	while (n-- != 0)
		*v++ = 0;
#endif
}
} // namespace

bool random_bytes(void* out, size_t size)
{
	return SecRandomCopyBytes(kSecRandomDefault, size, out) == errSecSuccess;
}

bool sha256(const void* data, size_t size, std::array<uint8_t, 32>& out)
{
	out.fill(0);
	CC_SHA256_CTX ctx;
	if (CC_SHA256_Init(&ctx) != 1)
		return false;
	// CC_SHA256_Update takes the bytes piecewise: the input goes through a stack block, wiped after
	// (it is a key) — the same shape the BCrypt version had with its 64-byte block.
	uint8_t block[64];
	const uint8_t* p = static_cast<const uint8_t*>(data);
	bool ok = true;
	for (size_t left = size; ok && left > 0;)
	{
		const size_t n = left < sizeof(block) ? left : sizeof(block);
		std::memcpy(block, p, n);
		ok = CC_SHA256_Update(&ctx, block, static_cast<CC_LONG>(n)) == 1;
		p += n;
		left -= n;
	}
	wipe(block, sizeof(block));
	if (ok)
		ok = CC_SHA256_Final(out.data(), &ctx) == 1;
	if (!ok)
		out.fill(0);
	return ok;
}
} // namespace coop::platform

#else // !__APPLE__

// Only macOS is wired for now; Windows keeps its BCrypt code in coop_session.cpp and never builds
// this file (it is not in xrCoop.vcxproj). A new platform fails loudly instead of silently
// returning false and pushing every player onto the deterministic key fallback.
#error "coop_platform_crypto.cpp: no crypto backend for this platform"

#endif // __APPLE__
