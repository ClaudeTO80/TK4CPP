/**
 * @file ConstantTime.h
 * @brief Constant-time byte comparison used by the JWT module (internal, not installed).
 * @details
 * The signature check of HS256 must not reveal, through timing, how many leading bytes of a forged signature
 * are correct. This header holds the one comparison the module uses for that purpose, so that the timing
 * test can exercise exactly the code path of the signature check.
 *
 * The header is private to the module: it lives in `src/`, and the public header does not include it.
 */

#pragma once

#include <cstddef>

#include <openssl/crypto.h>

/**
 * @namespace TK4CPP::JWT::detail
 * @brief Implementation helpers of the JWT module. Not part of the public interface.
 */
namespace TK4CPP::JWT::detail
{
	/**
	 * @brief Compares two byte ranges in time that does not depend on where they differ.
	 * @details Delegates to `CRYPTO_memcmp` from OpenSSL. The loop reads every byte of both ranges and does
	 * not stop at the first difference.
	 * @param a First range. Must hold @p n readable bytes.
	 * @param b Second range. Must hold @p n readable bytes.
	 * @param n Number of bytes to compare.
	 * @return True if the ranges are equal. A zero length compares equal.
	 * @note The length is not secret: the caller compares lengths first, as `Hs256ConstantTime::verify()` does.
	 */
	inline bool constantTimeEqual(const void* a, const void* b, std::size_t n) noexcept
	{
		return CRYPTO_memcmp(a, b, n) == 0;
	}
}
