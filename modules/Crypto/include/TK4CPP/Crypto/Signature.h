/**
 * @file Signature.h
 * @brief Asymmetric signatures: Ed25519, ECDSA P-256 with SHA-256, RSA PKCS#1 v1.5 and RSA-PSS with SHA-256.
 *
 * @details
 * Keys are opaque handles (`PrivateKey`, `PublicKey`). Each key has a fixed type (`KeyType`), and a
 * signature scheme can only be used with the key type it belongs to: `sign()` and `verify()` return
 * `ErrorCode::InvalidKey` on a mismatch. This is what stops an algorithm-confusion attack, where a
 * verifier is tricked into checking a token with the wrong kind of key.
 *
 * Signatures use the formats of the JOSE algorithms, so the JWT module can carry them unchanged:
 *  - ECDSA is returned as the fixed-size concatenation `r || s` (64 bytes for P-256), as in RFC 7518 section 3.4,
 *    not as DER.
 *  - Ed25519 is the 64-byte signature of RFC 8032 (pure EdDSA, no context).
 *  - RSA signatures are as long as the modulus.
 *
 * RSA keys must have at least `kMinRsaBits` bits. Weaker keys are rejected both when loaded and when used.
 *
 * @par References
 *  - [RFC 8032](https://www.rfc-editor.org/rfc/rfc8032) (Ed25519)
 *  - [RFC 7518](https://www.rfc-editor.org/rfc/rfc7518) (ES256, RS256, PS256)
 *  - [OpenSSL 3.0 EVP_DigestSign](https://docs.openssl.org/3.0/man3/EVP_DigestSignInit/)
 */
#pragma once

#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "TK4CPP/Crypto/Error.h"
#include "TK4CPP/Crypto/Export.h"

namespace TK4CPP::Crypto {

namespace detail {
/// Private access to the key handles, implemented in src/Signature.cpp.
struct KeyAccess;
} // namespace detail

/// Smallest RSA modulus, in bits, accepted by the module.
inline constexpr std::size_t kMinRsaBits = 2048;

/// Size, in bytes, of an ECDSA P-256 signature in raw `r || s` form.
inline constexpr std::size_t kEcdsaP256SignatureSize = 64;

/// Size, in bytes, of an Ed25519 signature.
inline constexpr std::size_t kEd25519SignatureSize = 64;

/**
 * @brief Type of the key material behind a PrivateKey or PublicKey.
 */
enum class KeyType {
    Ed25519, ///< Curve25519 key for EdDSA (RFC 8032).
    EcP256,  ///< NIST P-256 (prime256v1) key for ECDSA.
    Rsa,     ///< RSA key with at least kMinRsaBits bits.
};

/**
 * @brief Signature scheme: the key type and the hash/padding used together.
 */
enum class SignatureScheme {
    Ed25519,            ///< EdDSA over Ed25519. Requires KeyType::Ed25519.
    EcdsaP256Sha256,    ///< ECDSA over P-256 with SHA-256, raw `r || s` output. Requires KeyType::EcP256.
    RsaPkcs1v15Sha256,  ///< RSASSA-PKCS1-v1_5 with SHA-256. Requires KeyType::Rsa.
    RsaPssSha256,       ///< RSASSA-PSS with SHA-256 and a 32-byte salt. Requires KeyType::Rsa.
};

/**
 * @brief Returns true when @p scheme can be used with keys of type @p type.
 *
 * @param scheme Scheme to check.
 * @param type Key type to check.
 * @return `true` for the matching pairs listed in SignatureScheme, `false` otherwise.
 */
TK4CPP_CRYPTO_EXPORT bool isCompatible(SignatureScheme scheme, KeyType type) noexcept;

/**
 * @brief Returns the name of a KeyType as a string literal, for example `"EcP256"`.
 *
 * @param type Key type to name.
 * @return A static string. Never empty.
 */
TK4CPP_CRYPTO_EXPORT std::string_view toString(KeyType type) noexcept;

/**
 * @brief Public half of an asymmetric key. Copies share the same key material.
 *
 * @details
 * Obtain one with loadPublicKeyPem() or PrivateKey::publicKey(). A default-constructed PublicKey is
 * empty: it is not usable, and `type()` on it is undefined, so check the Result of the function that
 * produced it before use.
 */
class TK4CPP_CRYPTO_EXPORT PublicKey {
public:
    /** @brief Creates an empty key. Not usable until assigned from a load function. */
    PublicKey();

    /** @brief Copy constructor. The key material is shared, not duplicated. */
    PublicKey(const PublicKey& other);

    /** @brief Move constructor. */
    PublicKey(PublicKey&& other) noexcept;

    /** @brief Copy assignment. The key material is shared, not duplicated. */
    PublicKey& operator=(const PublicKey& other);

    /** @brief Move assignment. */
    PublicKey& operator=(PublicKey&& other) noexcept;

    /** @brief Destroys this handle. The key material is freed with the last copy. */
    ~PublicKey();

    /**
     * @brief Tells whether this handle holds no key.
     * @return `true` for a default-constructed handle that was never assigned a key.
     */
    bool empty() const noexcept;

    /**
     * @brief Returns the type of this key.
     * @return The KeyType of the key.
     * @note Undefined on an empty key: check empty() first.
     */
    KeyType type() const noexcept;

    /**
     * @brief Returns the RSA modulus size.
     * @return The size in bits for an RSA key, 0 for any other type.
     */
    std::size_t rsaBits() const noexcept;

    /**
     * @brief Exports the key as a SubjectPublicKeyInfo PEM block (`BEGIN PUBLIC KEY`).
     * @return The PEM text, or an error when the key is empty or OpenSSL fails.
     */
    Result<std::string> toPem() const;

    /** @brief Internal state. Defined in src/Signature.cpp. */
    struct Impl;

private:
    friend struct detail::KeyAccess;
    std::shared_ptr<const Impl> m_impl; ///< Shared key material; null for an empty key.
};

/**
 * @brief Private half of an asymmetric key. Copies share the same key material.
 *
 * @details
 * Keys are created with generatePrivateKey() or loaded with loadPrivateKeyPem(). Encrypted PEM
 * input is rejected: the module never asks for a passphrase.
 */
class TK4CPP_CRYPTO_EXPORT PrivateKey {
public:
    /** @brief Creates an empty key. Not usable until assigned from a generate or load function. */
    PrivateKey();

    /** @brief Copy constructor. The key material is shared, not duplicated. */
    PrivateKey(const PrivateKey& other);

    /** @brief Move constructor. */
    PrivateKey(PrivateKey&& other) noexcept;

    /** @brief Copy assignment. The key material is shared, not duplicated. */
    PrivateKey& operator=(const PrivateKey& other);

    /** @brief Move assignment. */
    PrivateKey& operator=(PrivateKey&& other) noexcept;

    /** @brief Destroys this handle. The key material is freed with the last copy. */
    ~PrivateKey();

    /**
     * @brief Tells whether this handle holds no key.
     * @return `true` for a default-constructed handle that was never assigned a key.
     */
    bool empty() const noexcept;

    /**
     * @brief Returns the type of this key.
     * @return The KeyType of the key.
     * @note Undefined on an empty key: check empty() first.
     */
    KeyType type() const noexcept;

    /**
     * @brief Returns the RSA modulus size.
     * @return The size in bits for an RSA key, 0 for any other type.
     */
    std::size_t rsaBits() const noexcept;

    /**
     * @brief Derives the matching public key.
     * @return The public key, or an error when this key is empty or OpenSSL fails.
     */
    Result<PublicKey> publicKey() const;

    /**
     * @brief Exports the key as an unencrypted PKCS#8 PEM block (`BEGIN PRIVATE KEY`).
     *
     * @details
     * The result is secret key material. Store it only with owner-only file permissions, and never log it.
     *
     * @return The PEM text, or an error when the key is empty or OpenSSL fails.
     */
    Result<std::string> toPkcs8Pem() const;

    /** @brief Internal state. Defined in src/Signature.cpp. */
    struct Impl;

private:
    friend struct detail::KeyAccess;
    std::shared_ptr<const Impl> m_impl; ///< Shared key material; null for an empty key.
};

/**
 * @brief Generates a new private key.
 *
 * @param type Key type to generate.
 * @param rsaBits Modulus size for KeyType::Rsa. Must be at least kMinRsaBits. Ignored for other types.
 * @return The new key, or `InvalidKey` for a weak RSA size, or `OpenSslFailure`.
 */
TK4CPP_CRYPTO_EXPORT Result<PrivateKey> generatePrivateKey(KeyType type, std::size_t rsaBits = 3072);

/**
 * @brief Loads a private key from a PEM block (PKCS#8 or traditional format).
 *
 * @param pem PEM text. Encrypted input is rejected with `InvalidKey`.
 * @return The key, or `InvalidFormat` when the text is not PEM, `InvalidKey` when the key type is
 *         unsupported (for example, an EC key on a curve other than P-256) or an RSA key is too small.
 */
TK4CPP_CRYPTO_EXPORT Result<PrivateKey> loadPrivateKeyPem(std::string_view pem);

/**
 * @brief Loads a public key from a SubjectPublicKeyInfo PEM block (`BEGIN PUBLIC KEY`).
 *
 * @param pem PEM text.
 * @return The key, or `InvalidFormat` when the text is not PEM, `InvalidKey` when the key type is
 *         unsupported or an RSA key is too small.
 */
TK4CPP_CRYPTO_EXPORT Result<PublicKey> loadPublicKeyPem(std::string_view pem);

/**
 * @brief Signs data with a private key.
 *
 * @param scheme Scheme to use. Must be compatible with the key type (see isCompatible()).
 * @param key Private key to sign with.
 * @param data Message to sign. The whole span is signed in one step.
 * @return The signature in the format described in the file overview, or `InvalidKey` on a scheme/key
 *         mismatch, or `OpenSslFailure`.
 */
TK4CPP_CRYPTO_EXPORT Result<std::vector<std::byte>> sign(SignatureScheme scheme, const PrivateKey& key,
                                                         std::span<const std::byte> data);

/**
 * @brief Verifies a signature.
 *
 * @param scheme Scheme the signature was made with. Must be compatible with the key type.
 * @param key Public key to verify with.
 * @param data Message the signature covers.
 * @param signature Signature bytes. A signature of the wrong length is reported as invalid, not as an error.
 * @return `true` when the signature is valid, `false` when it is not. An error is returned only for a
 *         scheme/key mismatch (`InvalidKey`), a weak key, or an OpenSSL failure.
 */
TK4CPP_CRYPTO_EXPORT Result<bool> verify(SignatureScheme scheme, const PublicKey& key,
                                         std::span<const std::byte> data,
                                         std::span<const std::byte> signature);

} // namespace TK4CPP::Crypto
