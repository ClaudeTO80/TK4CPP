/**
 * @file Hash.cpp
 * @brief Implementation of SHA-256 (one-shot and streaming) on top of OpenSSL EVP.
 *
 * @details
 * The one-shot function is implemented with Sha256Stream, so both paths share one code path.
 * OpenSSL types are confined to this file through the pimpl `Sha256Stream::Impl`.
 *
 * @see include/TK4CPP/Crypto/Hash.h
 * @see https://docs.openssl.org/3.0/man3/EVP_DigestInit/
 */
#include "TK4CPP/Crypto/Hash.h"

#include <openssl/evp.h>

#include <string>
#include <utility>

namespace TK4CPP::Crypto {

/**
 * @brief OpenSSL state of a Sha256Stream.
 *
 * @details
 * The context is owned through a unique_ptr with EVP_MD_CTX_free as deleter. `ctx` is null when
 * the context could not be created or initialised; in that case every operation reports
 * OpenSslFailure. `finished` is set by finish() and blocks further updates.
 */
struct Sha256Stream::Impl {
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx{EVP_MD_CTX_new(), EVP_MD_CTX_free}; ///< OpenSSL digest context.
    bool finished = false; ///< True after a successful finish().
};

namespace {

/**
 * @brief Builds an OpenSslFailure error with a fixed message.
 *
 * @param what Short description of the failed step.
 * @return The Error to return to the caller.
 */
Error openSslError(std::string what) {
    return Error{ErrorCode::OpenSslFailure, std::move(what)};
}

/**
 * @brief Builds an InvalidState error for a stream that cannot be used.
 *
 * @return The Error to return to the caller.
 */
Error invalidStateError() {
    return Error{ErrorCode::InvalidState, "stream already finished or moved from"};
}

} // namespace

/**
 * @details
 * Initialises the context for SHA-256. If the context cannot be allocated or initialised, the
 * context is released and left null, so later calls report OpenSslFailure.
 */
Sha256Stream::Sha256Stream() : impl_(std::make_unique<Impl>()) {
    if (impl_->ctx && EVP_DigestInit_ex(impl_->ctx.get(), EVP_sha256(), nullptr) != 1) {
        impl_->ctx.reset();
    }
}

Sha256Stream::~Sha256Stream() = default;

Sha256Stream::Sha256Stream(Sha256Stream&& other) noexcept = default;

Sha256Stream& Sha256Stream::operator=(Sha256Stream&& other) noexcept = default;

/**
 * @details
 * An empty span returns success without calling OpenSSL.
 */
Result<void> Sha256Stream::update(std::span<const std::byte> data) {
    if (!impl_ || impl_->finished) {
        return std::unexpected(invalidStateError());
    }
    if (!impl_->ctx) {
        return std::unexpected(openSslError("SHA-256 context not initialised"));
    }
    if (data.empty()) {
        return {};
    }
    if (EVP_DigestUpdate(impl_->ctx.get(), data.data(), data.size()) != 1) {
        return std::unexpected(openSslError("EVP_DigestUpdate failed"));
    }
    return {};
}

/**
 * @details
 * Writes the 32-byte digest and marks the stream finished. A second call returns InvalidState.
 */
Result<Digest> Sha256Stream::finish() {
    if (!impl_ || impl_->finished) {
        return std::unexpected(invalidStateError());
    }
    if (!impl_->ctx) {
        return std::unexpected(openSslError("SHA-256 context not initialised"));
    }
    Digest out{};
    unsigned int written = 0;
    if (EVP_DigestFinal_ex(impl_->ctx.get(), out.data(), &written) != 1 || written != out.size()) {
        return std::unexpected(openSslError("EVP_DigestFinal_ex failed"));
    }
    impl_->finished = true;
    return out;
}

/**
 * @details
 * Creates a stream, feeds it the whole input in one update, and finishes it.
 */
Result<Digest> sha256(std::span<const std::byte> data) {
    Sha256Stream stream;
    if (auto updated = stream.update(data); !updated) {
        return std::unexpected(updated.error());
    }
    return stream.finish();
}

} // namespace TK4CPP::Crypto
