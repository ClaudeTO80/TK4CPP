/**
 * @file Signature.cpp
 * @brief Implementation of the asymmetric signature API (Ed25519, ECDSA P-256, RSA).
 *
 * @details
 * OpenSSL 3 EVP interfaces only: EVP_PKEY for keys, EVP_DigestSign/Verify for signatures and
 * PEM readers and writers for import and export. ECDSA signatures are converted between the DER
 * encoding used by OpenSSL and the raw `r || s` encoding of RFC 7518 section 3.4.
 *
 * @see include/TK4CPP/Crypto/Signature.h
 */
#include "TK4CPP/Crypto/Signature.h"

#include <openssl/bio.h>
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/ec.h>
#include <openssl/ecdsa.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>

#include <climits>
#include <cstring>
#include <memory>
#include <optional>
#include <utility>

#include "Internal.h"

namespace TK4CPP::Crypto {

namespace {

struct BioDeleter {
    void operator()(BIO* b) const noexcept { BIO_free(b); }
};
using BioPtr = std::unique_ptr<BIO, BioDeleter>;

struct PkeyDeleter {
    void operator()(EVP_PKEY* p) const noexcept { EVP_PKEY_free(p); }
};
using PkeyPtr = std::unique_ptr<EVP_PKEY, PkeyDeleter>;

struct PkeyCtxDeleter {
    void operator()(EVP_PKEY_CTX* c) const noexcept { EVP_PKEY_CTX_free(c); }
};
using PkeyCtxPtr = std::unique_ptr<EVP_PKEY_CTX, PkeyCtxDeleter>;

struct MdCtxDeleter {
    void operator()(EVP_MD_CTX* c) const noexcept { EVP_MD_CTX_free(c); }
};
using MdCtxPtr = std::unique_ptr<EVP_MD_CTX, MdCtxDeleter>;

struct EcdsaSigDeleter {
    void operator()(ECDSA_SIG* s) const noexcept { ECDSA_SIG_free(s); }
};
using EcdsaSigPtr = std::unique_ptr<ECDSA_SIG, EcdsaSigDeleter>;

/// Modulus size bounds used when generating an RSA key. The upper bound keeps generation time sane.
constexpr std::size_t kMaxRsaBits = 16384;

/// PSS salt length: equal to the SHA-256 output size, the usual choice for RS/PS signatures.
constexpr int kPssSaltLength = 32;

/// Group name OpenSSL reports for the NIST P-256 curve.
constexpr const char* kP256GroupName = "prime256v1";

/**
 * @brief Password callback that refuses to prompt.
 *
 * @details
 * OpenSSL asks the terminal for a passphrase when a PEM key is encrypted and no callback is given.
 * This callback returns zero, so encrypted input fails instead of blocking on a prompt.
 */
int refusePassphrase(char* /*buf*/, int /*size*/, int /*rwflag*/, void* /*userdata*/) {
    return 0;
}

Error makeError(ErrorCode code, std::string message) {
    return Error{code, std::move(message)};
}

/// Maps the most recent OpenSSL error to a failure, then clears the OpenSSL error queue.
Error openSslError(std::string message) {
    const unsigned long code = ERR_peek_last_error();
    ERR_clear_error();
    if (code != 0) {
        char buf[256] = {};
        ERR_error_string_n(code, buf, sizeof buf);
        message += ": ";
        message += buf;
    }
    return makeError(ErrorCode::OpenSslFailure, std::move(message));
}

struct KeyInfo {
    KeyType type;
    std::size_t rsaBits;
};

/**
 * @brief Identifies a key and checks that it is one the module accepts.
 *
 * @param pkey Key to inspect. Must not be null.
 * @return Type and RSA size, or `InvalidKey` for a weak RSA key or an unsupported EC curve,
 *         `UnsupportedScheme` for any other key type.
 */
Result<KeyInfo> classify(const EVP_PKEY* pkey) {
    switch (EVP_PKEY_get_base_id(pkey)) {
        case EVP_PKEY_ED25519:
            return KeyInfo{KeyType::Ed25519, 0};
        case EVP_PKEY_RSA: {
            const int bits = EVP_PKEY_get_bits(pkey);
            if (bits < 0 || static_cast<std::size_t>(bits) < kMinRsaBits) {
                return std::unexpected(makeError(ErrorCode::InvalidKey,
                                                 "RSA modulus is below " + std::to_string(kMinRsaBits) + " bits"));
            }
            return KeyInfo{KeyType::Rsa, static_cast<std::size_t>(bits)};
        }
        case EVP_PKEY_EC: {
            char group[64] = {};
            std::size_t length = 0;
            if (EVP_PKEY_get_utf8_string_param(pkey, OSSL_PKEY_PARAM_GROUP_NAME, group, sizeof group, &length) != 1) {
                return std::unexpected(openSslError("cannot read the EC group name"));
            }
            if (std::string_view(group, length) != kP256GroupName) {
                return std::unexpected(makeError(ErrorCode::InvalidKey, "EC curve is not P-256"));
            }
            return KeyInfo{KeyType::EcP256, 0};
        }
        default:
            return std::unexpected(makeError(ErrorCode::UnsupportedScheme, "key type is not supported"));
    }
}

/// Converts an ECDSA signature from DER (OpenSSL) to raw `r || s`, each half padded to 32 bytes.
Result<std::vector<std::byte>> derToRaw(const std::vector<std::byte>& der) {
    const auto* cursor = reinterpret_cast<const unsigned char*>(der.data());
    EcdsaSigPtr sig(d2i_ECDSA_SIG(nullptr, &cursor, static_cast<long>(der.size())));
    if (!sig || cursor != reinterpret_cast<const unsigned char*>(der.data()) + der.size()) {
        return std::unexpected(makeError(ErrorCode::OpenSslFailure, "cannot decode the ECDSA signature"));
    }
    const BIGNUM* r = nullptr;
    const BIGNUM* s = nullptr;
    ECDSA_SIG_get0(sig.get(), &r, &s);

    std::vector<std::byte> raw(kEcdsaP256SignatureSize);
    auto* out = reinterpret_cast<unsigned char*>(raw.data());
    const int half = static_cast<int>(kEcdsaP256SignatureSize / 2);
    if (BN_bn2binpad(r, out, half) != half || BN_bn2binpad(s, out + half, half) != half) {
        return std::unexpected(makeError(ErrorCode::OpenSslFailure, "ECDSA component does not fit in 32 bytes"));
    }
    return raw;
}

/// Converts a raw `r || s` ECDSA signature to DER, the form OpenSSL verifies.
Result<std::vector<std::byte>> rawToDer(std::span<const std::byte> raw) {
    const std::size_t half = kEcdsaP256SignatureSize / 2;
    const auto* bytes = reinterpret_cast<const unsigned char*>(raw.data());

    EcdsaSigPtr sig(ECDSA_SIG_new());
    if (!sig) {
        return std::unexpected(openSslError("ECDSA_SIG_new failed"));
    }
    BIGNUM* r = BN_bin2bn(bytes, static_cast<int>(half), nullptr);
    BIGNUM* s = BN_bin2bn(bytes + half, static_cast<int>(half), nullptr);
    if (!r || !s || ECDSA_SIG_set0(sig.get(), r, s) != 1) {
        BN_free(r);
        BN_free(s);
        return std::unexpected(openSslError("cannot build the ECDSA signature"));
    }
    // set0 took ownership of r and s on success.

    const int length = i2d_ECDSA_SIG(sig.get(), nullptr);
    if (length <= 0) {
        return std::unexpected(openSslError("cannot encode the ECDSA signature"));
    }
    std::vector<std::byte> der(static_cast<std::size_t>(length));
    auto* cursor = reinterpret_cast<unsigned char*>(der.data());
    if (i2d_ECDSA_SIG(sig.get(), &cursor) != length) {
        return std::unexpected(openSslError("cannot encode the ECDSA signature"));
    }
    return der;
}

/// Digest used by a scheme. Ed25519 hashes internally and takes no external digest.
const EVP_MD* digestFor(SignatureScheme scheme) {
    return scheme == SignatureScheme::Ed25519 ? nullptr : EVP_sha256();
}

/// Sets RSA-PSS parameters on a signing or verifying context. A no-op for other schemes.
bool configurePadding(SignatureScheme scheme, EVP_PKEY_CTX* ctx) {
    if (scheme == SignatureScheme::RsaPkcs1v15Sha256) {
        return EVP_PKEY_CTX_set_rsa_padding(ctx, RSA_PKCS1_PADDING) == 1;
    }
    if (scheme == SignatureScheme::RsaPssSha256) {
        return EVP_PKEY_CTX_set_rsa_padding(ctx, RSA_PKCS1_PSS_PADDING) == 1 &&
               EVP_PKEY_CTX_set_rsa_pss_saltlen(ctx, kPssSaltLength) == 1;
    }
    return true;
}

/// Exports a key with the given PEM writer and returns the text.
template <class Writer>
Result<std::string> writePem(Writer&& writer, const char* what) {
    BioPtr bio(BIO_new(BIO_s_mem()));
    if (!bio || writer(bio.get()) != 1) {
        return std::unexpected(openSslError(std::string("cannot export ") + what));
    }
    char* data = nullptr;
    const long length = BIO_get_mem_data(bio.get(), &data);
    if (length <= 0 || data == nullptr) {
        return std::unexpected(openSslError(std::string("empty export of ") + what));
    }
    return std::string(data, static_cast<std::size_t>(length));
}

} // namespace

struct PublicKey::Impl {
    PkeyPtr pkey;
    KeyType type;
    std::size_t rsaBits;
};

struct PrivateKey::Impl {
    PkeyPtr pkey;
    KeyType type;
    std::size_t rsaBits;
};

namespace detail {

/// Builds key handles from their internal state. Friend of both key classes.
struct KeyAccess {
    static PublicKey makePublic(std::shared_ptr<const PublicKey::Impl> impl) {
        PublicKey key;
        key.m_impl = std::move(impl);
        return key;
    }

    static PrivateKey makePrivate(std::shared_ptr<const PrivateKey::Impl> impl) {
        PrivateKey key;
        key.m_impl = std::move(impl);
        return key;
    }

    static const std::shared_ptr<const PublicKey::Impl>& publicImpl(const PublicKey& key) noexcept {
        return key.m_impl;
    }

    static const std::shared_ptr<const PrivateKey::Impl>& privateImpl(const PrivateKey& key) noexcept {
        return key.m_impl;
    }
};

} // namespace detail

bool isCompatible(SignatureScheme scheme, KeyType type) noexcept {
    switch (scheme) {
        case SignatureScheme::Ed25519:           return type == KeyType::Ed25519;
        case SignatureScheme::EcdsaP256Sha256:   return type == KeyType::EcP256;
        case SignatureScheme::RsaPkcs1v15Sha256:
        case SignatureScheme::RsaPssSha256:      return type == KeyType::Rsa;
    }
    return false;
}

std::string_view toString(KeyType type) noexcept {
    switch (type) {
        case KeyType::Ed25519: return "Ed25519";
        case KeyType::EcP256:  return "EcP256";
        case KeyType::Rsa:     return "Rsa";
    }
    return "Unknown";
}

// ---- PublicKey -------------------------------------------------------------------------------

PublicKey::PublicKey() = default;
PublicKey::PublicKey(const PublicKey& other) = default;
PublicKey::PublicKey(PublicKey&& other) noexcept = default;
PublicKey& PublicKey::operator=(const PublicKey& other) = default;
PublicKey& PublicKey::operator=(PublicKey&& other) noexcept = default;
PublicKey::~PublicKey() = default;

bool PublicKey::empty() const noexcept {
    return !m_impl;
}

KeyType PublicKey::type() const noexcept {
    return m_impl->type;
}

std::size_t PublicKey::rsaBits() const noexcept {
    return m_impl ? m_impl->rsaBits : 0;
}

Result<std::string> PublicKey::toPem() const {
    if (!m_impl) {
        return std::unexpected(makeError(ErrorCode::InvalidKey, "public key is empty"));
    }
    return writePem([&](BIO* bio) { return PEM_write_bio_PUBKEY(bio, m_impl->pkey.get()); }, "public key");
}

Result<PublicKey> loadPublicKeyPem(std::string_view pem) {
    if (pem.size() > static_cast<std::size_t>(INT_MAX)) {
        return std::unexpected(makeError(ErrorCode::InvalidLength, "PEM text is too large"));
    }
    ERR_clear_error();
    BioPtr bio(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())));
    if (!bio) {
        return std::unexpected(openSslError("BIO_new_mem_buf failed"));
    }
    PkeyPtr key(PEM_read_bio_PUBKEY(bio.get(), nullptr, nullptr, nullptr));
    if (!key) {
        ERR_clear_error();
        return std::unexpected(makeError(ErrorCode::InvalidFormat, "text is not a PEM public key"));
    }
    auto info = classify(key.get());
    if (!info) {
        return std::unexpected(info.error());
    }
    auto impl = std::make_shared<const PublicKey::Impl>(
        PublicKey::Impl{std::move(key), info->type, info->rsaBits});
    return detail::KeyAccess::makePublic(std::move(impl));
}

// ---- PrivateKey ------------------------------------------------------------------------------

PrivateKey::PrivateKey() = default;
PrivateKey::PrivateKey(const PrivateKey& other) = default;
PrivateKey::PrivateKey(PrivateKey&& other) noexcept = default;
PrivateKey& PrivateKey::operator=(const PrivateKey& other) = default;
PrivateKey& PrivateKey::operator=(PrivateKey&& other) noexcept = default;
PrivateKey::~PrivateKey() = default;

bool PrivateKey::empty() const noexcept {
    return !m_impl;
}

KeyType PrivateKey::type() const noexcept {
    return m_impl->type;
}

std::size_t PrivateKey::rsaBits() const noexcept {
    return m_impl ? m_impl->rsaBits : 0;
}

Result<PublicKey> PrivateKey::publicKey() const {
    if (!m_impl) {
        return std::unexpected(makeError(ErrorCode::InvalidKey, "private key is empty"));
    }
    auto pem = writePem([&](BIO* bio) { return PEM_write_bio_PUBKEY(bio, m_impl->pkey.get()); }, "public key");
    if (!pem) {
        return std::unexpected(pem.error());
    }
    return loadPublicKeyPem(*pem);
}

Result<std::string> PrivateKey::toPkcs8Pem() const {
    if (!m_impl) {
        return std::unexpected(makeError(ErrorCode::InvalidKey, "private key is empty"));
    }
    return writePem(
        [&](BIO* bio) {
            return PEM_write_bio_PrivateKey(bio, m_impl->pkey.get(), nullptr, nullptr, 0, nullptr, nullptr);
        },
        "private key");
}

Result<PrivateKey> generatePrivateKey(KeyType type, std::size_t rsaBits) {
    int id = EVP_PKEY_ED25519;
    switch (type) {
        case KeyType::Ed25519:
            id = EVP_PKEY_ED25519;
            break;
        case KeyType::EcP256:
            id = EVP_PKEY_EC;
            break;
        case KeyType::Rsa:
            if (rsaBits < kMinRsaBits || rsaBits > kMaxRsaBits) {
                return std::unexpected(makeError(ErrorCode::InvalidKey,
                                                 "RSA size must be between " + std::to_string(kMinRsaBits) +
                                                     " and " + std::to_string(kMaxRsaBits) + " bits"));
            }
            id = EVP_PKEY_RSA;
            break;
    }

    ERR_clear_error();
    PkeyCtxPtr ctx(EVP_PKEY_CTX_new_id(id, nullptr));
    if (!ctx || EVP_PKEY_keygen_init(ctx.get()) != 1) {
        return std::unexpected(openSslError("key generation init failed"));
    }
    if (type == KeyType::EcP256 && EVP_PKEY_CTX_set_group_name(ctx.get(), kP256GroupName) != 1) {
        return std::unexpected(openSslError("cannot select the P-256 curve"));
    }
    if (type == KeyType::Rsa &&
        EVP_PKEY_CTX_set_rsa_keygen_bits(ctx.get(), static_cast<int>(rsaBits)) != 1) {
        return std::unexpected(openSslError("cannot set the RSA size"));
    }

    EVP_PKEY* raw = nullptr;
    if (EVP_PKEY_keygen(ctx.get(), &raw) != 1) {
        return std::unexpected(openSslError("key generation failed"));
    }
    PkeyPtr key(raw);
    auto info = classify(key.get());
    if (!info) {
        return std::unexpected(info.error());
    }
    auto impl = std::make_shared<const PrivateKey::Impl>(
        PrivateKey::Impl{std::move(key), info->type, info->rsaBits});
    return detail::KeyAccess::makePrivate(std::move(impl));
}

Result<PrivateKey> loadPrivateKeyPem(std::string_view pem) {
    if (pem.size() > static_cast<std::size_t>(INT_MAX)) {
        return std::unexpected(makeError(ErrorCode::InvalidLength, "PEM text is too large"));
    }
    ERR_clear_error();
    BioPtr bio(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())));
    if (!bio) {
        return std::unexpected(openSslError("BIO_new_mem_buf failed"));
    }
    PkeyPtr key(PEM_read_bio_PrivateKey(bio.get(), nullptr, refusePassphrase, nullptr));
    if (!key) {
        ERR_clear_error();
        return std::unexpected(makeError(ErrorCode::InvalidFormat,
                                         "text is not an unencrypted PEM private key"));
    }
    auto info = classify(key.get());
    if (!info) {
        return std::unexpected(info.error());
    }
    auto impl = std::make_shared<const PrivateKey::Impl>(
        PrivateKey::Impl{std::move(key), info->type, info->rsaBits});
    return detail::KeyAccess::makePrivate(std::move(impl));
}

// ---- Sign and verify -------------------------------------------------------------------------

Result<std::vector<std::byte>> sign(SignatureScheme scheme, const PrivateKey& key,
                                    std::span<const std::byte> data) {
    const auto& impl = detail::KeyAccess::privateImpl(key);
    if (!impl) {
        return std::unexpected(makeError(ErrorCode::InvalidKey, "private key is empty"));
    }
    if (!isCompatible(scheme, impl->type)) {
        return std::unexpected(makeError(ErrorCode::InvalidKey, "scheme does not match the key type"));
    }

    ERR_clear_error();
    MdCtxPtr md(EVP_MD_CTX_new());
    EVP_PKEY_CTX* rawCtx = nullptr;
    if (!md || EVP_DigestSignInit(md.get(), &rawCtx, digestFor(scheme), nullptr, impl->pkey.get()) != 1) {
        return std::unexpected(openSslError("EVP_DigestSignInit failed"));
    }
    if (!configurePadding(scheme, rawCtx)) {
        return std::unexpected(openSslError("cannot set the RSA padding"));
    }

    const auto* message = static_cast<const unsigned char*>(detail::nonNullData(data));
    std::size_t length = 0;
    if (EVP_DigestSign(md.get(), nullptr, &length, message, data.size()) != 1) {
        return std::unexpected(openSslError("cannot size the signature"));
    }
    std::vector<std::byte> out(length);
    auto* outBytes = reinterpret_cast<unsigned char*>(out.data());
    if (EVP_DigestSign(md.get(), outBytes, &length, message, data.size()) != 1) {
        return std::unexpected(openSslError("signing failed"));
    }
    out.resize(length);

    if (scheme == SignatureScheme::EcdsaP256Sha256) {
        return derToRaw(out);
    }
    return out;
}

Result<bool> verify(SignatureScheme scheme, const PublicKey& key, std::span<const std::byte> data,
                    std::span<const std::byte> signature) {
    const auto& impl = detail::KeyAccess::publicImpl(key);
    if (!impl) {
        return std::unexpected(makeError(ErrorCode::InvalidKey, "public key is empty"));
    }
    if (!isCompatible(scheme, impl->type)) {
        return std::unexpected(makeError(ErrorCode::InvalidKey, "scheme does not match the key type"));
    }

    // Wrong sizes are invalid signatures, not errors: the caller sent bad input.
    std::vector<std::byte> der;
    std::span<const std::byte> sigBytes = signature;
    switch (scheme) {
        case SignatureScheme::EcdsaP256Sha256: {
            if (signature.size() != kEcdsaP256SignatureSize) {
                return false;
            }
            auto converted = rawToDer(signature);
            if (!converted) {
                return std::unexpected(converted.error());
            }
            der = std::move(*converted);
            sigBytes = der;
            break;
        }
        case SignatureScheme::Ed25519:
            if (signature.size() != kEd25519SignatureSize) {
                return false;
            }
            break;
        case SignatureScheme::RsaPkcs1v15Sha256:
        case SignatureScheme::RsaPssSha256:
            if (signature.size() != (impl->rsaBits + 7) / 8) {
                return false;
            }
            break;
    }

    ERR_clear_error();
    MdCtxPtr md(EVP_MD_CTX_new());
    EVP_PKEY_CTX* rawCtx = nullptr;
    if (!md || EVP_DigestVerifyInit(md.get(), &rawCtx, digestFor(scheme), nullptr, impl->pkey.get()) != 1) {
        return std::unexpected(openSslError("EVP_DigestVerifyInit failed"));
    }
    if (!configurePadding(scheme, rawCtx)) {
        return std::unexpected(openSslError("cannot set the RSA padding"));
    }

    const auto* message = static_cast<const unsigned char*>(detail::nonNullData(data));
    const auto* sigPtr = static_cast<const unsigned char*>(detail::nonNullData(sigBytes));
    const int result = EVP_DigestVerify(md.get(), sigPtr, sigBytes.size(), message, data.size());
    if (result == 1) {
        return true;
    }
    // 0 is a bad signature. A negative value means OpenSSL could not parse the signature, which is
    // also a bad signature from the caller's point of view. Clear the queue so it does not leak out.
    ERR_clear_error();
    return false;
}

} // namespace TK4CPP::Crypto
