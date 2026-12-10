/**
 * @file Hash.h
 * @brief SHA-256 message digest, one-shot and streaming.
 *
 * @details
 * SHA-256 produces a 32-byte digest. Use sha256() when the whole input is in memory, and
 * Sha256Stream when the input arrives in pieces, for example when hashing a file in 5 MB
 * chunks. Both paths produce the same digest for the same bytes.
 *
 * @par Example
 * @code
 * TK4CPP::Crypto::Sha256Stream stream;
 * for (auto chunk : chunks) {
 *     if (auto r = stream.update(chunk); !r) { return; }
 * }
 * auto digest = stream.finish();   // Result<Digest>
 * @endcode
 *
 * @par References
 *  - [FIPS 180-4, Secure Hash Standard](https://csrc.nist.gov/pubs/fips/180-4/upd1/final)
 *  - [NIST SHA-2 test vectors](https://csrc.nist.gov/projects/cryptographic-algorithm-validation-program/secure-hashing)
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

#include "TK4CPP/Crypto/Error.h"
#include "TK4CPP/Crypto/Export.h"

namespace TK4CPP::Crypto {

/// Size in bytes of a SHA-256 digest.
inline constexpr std::size_t kSha256DigestSize = 32;

/**
 * @brief A SHA-256 digest: 32 bytes.
 */
using Digest = std::array<std::uint8_t, kSha256DigestSize>;

/**
 * @brief Computes the SHA-256 digest of a complete input.
 *
 * @details
 * An empty input is valid and produces the digest of zero bytes
 * (`e3b0c442...b855`).
 *
 * @param data Bytes to hash. May be empty.
 * @return The digest, or an Error with code OpenSslFailure.
 */
TK4CPP_CRYPTO_EXPORT Result<Digest> sha256(std::span<const std::byte> data);

/**
 * @brief Incremental SHA-256 computation.
 *
 * @details
 * Call update() any number of times, then finish() once. After finish(), the stream cannot be
 * updated or finished again; create a new stream instead. A moved-from stream reports
 * InvalidState.
 *
 * @note Not thread-safe: use one stream per thread.
 *
 * @see sha256
 */
class TK4CPP_CRYPTO_EXPORT Sha256Stream {
public:
    /**
     * @brief Creates a stream ready for update().
     *
     * @details
     * If the underlying OpenSSL context cannot be created, update() and finish() later return
     * OpenSslFailure. The constructor itself does not throw for that reason.
     */
    Sha256Stream();

    /// Destroys the OpenSSL context. The internal state is not wiped: if the hashed input was
    /// secret, call secureWipe() on the input buffers yourself.
    ~Sha256Stream();

    /**
     * @brief Move constructor.
     *
     * @details
     * The source is left in a state where every call reports InvalidState.
     *
     * @param other Stream to take ownership of.
     */
    Sha256Stream(Sha256Stream&& other) noexcept;

    /**
     * @brief Move assignment.
     *
     * @details
     * The previous state of this stream is released; the source is left moved-from.
     *
     * @param other Stream to take ownership of.
     * @return A reference to this stream.
     */
    Sha256Stream& operator=(Sha256Stream&& other) noexcept;

    /**
     * @brief Copy constructor, deleted.
     *
     * @details
     * A copy would silently duplicate the hashing state, so copying is not allowed.
     *
     * @param other Stream that would have been copied.
     */
    Sha256Stream(const Sha256Stream& other) = delete;

    /**
     * @brief Copy assignment, deleted.
     *
     * @details
     * See the copy constructor.
     *
     * @param other Stream that would have been copied.
     * @return Not returned: the operator is deleted.
     */
    Sha256Stream& operator=(const Sha256Stream& other) = delete;

    /**
     * @brief Feeds more bytes into the digest.
     *
     * @param data Bytes to append. An empty span is accepted and changes nothing.
     * @return Success, or an Error with code InvalidState (after finish() or after a move) or
     *         OpenSslFailure.
     */
    Result<void> update(std::span<const std::byte> data);

    /**
     * @brief Completes the digest.
     *
     * @return The 32-byte digest, or an Error with code InvalidState (already finished or
     *         moved from) or OpenSslFailure.
     */
    Result<Digest> finish();

private:
    struct Impl;                 ///< OpenSSL state, defined in src/Hash.cpp.
    std::unique_ptr<Impl> impl_; ///< Null only in a moved-from stream.
};

} // namespace TK4CPP::Crypto
