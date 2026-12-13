/**
 * @file Token.h
 * @brief Asymmetric JSON Web Tokens: issuing with a private key, verifying with a public key.
 *
 * @details
 * This header adds the asymmetric half of the module next to the HS256 facade of JWTHandler.h.
 * Three classes cover the life of a token:
 *  - Signer issues tokens with one active private key. Each key is bound to one algorithm.
 *  - Verifier checks tokens against a set of public keys. Each key is bound to one algorithm.
 *  - RevocationList holds the `jti` values of tokens that must be refused before they expire.
 *
 * @par Algorithm binding
 * A key is registered together with its algorithm, for example `addKey("ops-1", key, Algorithm::EdDSA)`.
 * A token is accepted only when its `kid` header names a registered key and its `alg` header equals the
 * algorithm bound to that key. The `alg` header never selects the algorithm, so an attacker cannot make the
 * verifier check an EdDSA token with an RSA key, nor accept `alg: none`.
 *
 * @par Supported algorithms
 *  | Algorithm | Key | Signature |
 *  | --------- | --- | --------- |
 *  | EdDSA     | Ed25519 | RFC 8032, 64 bytes |
 *  | ES256     | NIST P-256 | ECDSA, raw `r \|\| s`, 64 bytes |
 *  | RS256     | RSA, at least 2048 bits | PKCS#1 v1.5 with SHA-256 |
 *  | PS256     | RSA, at least 2048 bits | RSASSA-PSS with SHA-256 |
 *
 * HS256 stays in JWTHandler. It is a symmetric scheme: every party that can verify can also sign, so it
 * suits only a single trusted process.
 *
 * @par Claims
 * Issued tokens carry `iss`, `sub`, `aud`, `jti`, `iat`, `nbf`, `exp` and `roles`. The verifier requires all
 * of them except `roles`, which is optional and defaults to empty.
 *
 * @par References
 *  - [RFC 7519](https://www.rfc-editor.org/rfc/rfc7519) (JWT claims)
 *  - [RFC 7515](https://www.rfc-editor.org/rfc/rfc7515) (JWS compact serialization)
 *  - [RFC 7518](https://www.rfc-editor.org/rfc/rfc7518) (ES256, RS256, PS256)
 *  - [RFC 8037](https://www.rfc-editor.org/rfc/rfc8037) (EdDSA)
 */
#pragma once

#include <chrono>
#include <expected>
#include <cstddef>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "TK4CPP/Crypto/Signature.h"
#include "TK4CPP/JWT/Export.h"

namespace TK4CPP::JWT {

class RevocationList;

/// Time point used for every claim and clock check.
using TimePoint = std::chrono::system_clock::time_point;

/**
 * @brief Reason why a token or a login failed.
 *
 * @see TokenError
 */
enum class TokenErrorCode {
    MalformedToken,      ///< The token is not three base64url segments, or its header or payload is not valid JSON of the right shape.
    UnsupportedAlgorithm,///< The `alg` header is not one of the supported algorithms (for example `none` or `HS256`).
    UnknownKeyId,        ///< The `kid` header is missing or names no registered key.
    AlgorithmKeyMismatch,///< The `alg` header is a supported algorithm, but not the one bound to the key.
    InvalidSignature,    ///< The signature does not match the signing input.
    MissingClaim,        ///< A required claim is absent.
    WrongIssuer,         ///< The `iss` claim is not the expected issuer.
    WrongAudience,       ///< The `aud` claim does not include the expected audience.
    Expired,             ///< The token is past `exp` plus the clock skew.
    NotYetValid,         ///< The token is before `nbf` (or `iat`) minus the clock skew.
    Revoked,             ///< The `jti` of the token is in the revocation list.
    InvalidConfiguration,///< A signer, verifier or policy was set up with an unusable value.
    InvalidKey,          ///< A key is not usable for the algorithm it was registered with.
    InvalidCredentials,  ///< The username or password is wrong. The same code is used for both, on purpose.
    AccountLocked,       ///< Too many failed logins for this username. Retry after the lockout ends.
    InternalFailure,     ///< The cryptographic layer failed (for example, OpenSSL could not allocate a context).
};

/**
 * @brief Failure description returned by the asymmetric JWT API.
 */
struct TK4CPP_JWT_EXPORT TokenError {
    TokenErrorCode code;  ///< Machine-readable reason.
    std::string message;  ///< Human-readable detail, for logs. Do not match on its text.
};

/// Result type of the asymmetric JWT API.
template <class T>
using TokenResult = std::expected<T, TokenError>;

/**
 * @brief Signature algorithms supported by the asymmetric API.
 */
enum class Algorithm {
    EdDSA, ///< Ed25519, RFC 8032.
    ES256, ///< ECDSA with P-256 and SHA-256.
    RS256, ///< RSASSA-PKCS1-v1_5 with SHA-256, RSA 2048 bits or more.
    PS256, ///< RSASSA-PSS with SHA-256, RSA 2048 bits or more.
};

/**
 * @brief Returns the JOSE name of an algorithm, as written in the `alg` header.
 * @param alg Algorithm to name.
 * @return `"EdDSA"`, `"ES256"`, `"RS256"` or `"PS256"`.
 */
TK4CPP_JWT_EXPORT std::string_view toString(Algorithm alg) noexcept;

/**
 * @brief Parses a JOSE algorithm name.
 * @param name Value of an `alg` header.
 * @return The algorithm, or `std::nullopt` for any name that is not supported (including `none`).
 */
TK4CPP_JWT_EXPORT std::optional<Algorithm> algorithmFromName(std::string_view name) noexcept;

/**
 * @brief Returns the Crypto scheme that implements an algorithm.
 * @param alg Algorithm to map.
 * @return The scheme to pass to TK4CPP::Crypto::sign() and verify().
 */
TK4CPP_JWT_EXPORT TK4CPP::Crypto::SignatureScheme schemeOf(Algorithm alg) noexcept;

/**
 * @brief Claims of a token. Times are whole seconds when serialized.
 */
struct TK4CPP_JWT_EXPORT Claims {
    std::string subject;                ///< `sub`: the operator or service the token is for.
    std::vector<std::string> audience;  ///< `aud`: the services that may accept the token.
    std::string tokenId;                ///< `jti`: unique identifier. Left empty, Signer::issue() generates one.
    std::vector<std::string> roles;     ///< `roles`: authorization roles, copied as they are.
    std::string issuer;                 ///< `iss`: set by Signer::issue() and checked by Verifier::verify().
    TimePoint issuedAt{};               ///< `iat`: set by Signer::issue() and checked by Verifier::verify().
    TimePoint notBefore{};              ///< `nbf`: set by Signer::issue() and checked by Verifier::verify().
    TimePoint expiresAt{};              ///< `exp`: set by Signer::issue() and checked by Verifier::verify().
};

/**
 * @brief Longest lifetime a token may be issued with. Longer lifetimes are rejected.
 */
inline constexpr std::chrono::seconds kMaxTokenLifetime{24 * 60 * 60};

/**
 * @brief Issues signed tokens with one active key.
 *
 * @details
 * Keys are added with addKey() and the first key added becomes active. setActiveKey() rotates the signing
 * key; keys that are no longer active stay available only if the Verifier still holds their public half.
 * Configure a Signer fully before sharing it: it has no internal locking.
 */
class TK4CPP_JWT_EXPORT Signer {
public:
    /**
     * @brief Creates a signer for an issuer name.
     * @param issuer Value written to `iss`. Must be non-empty and at most 256 characters.
     * @return The signer, or `InvalidConfiguration` for an empty or too long issuer.
     */
    static TokenResult<Signer> create(std::string issuer);

    /**
     * @brief Registers a private key under a key id.
     *
     * @param kid Key id written to the `kid` header. Letters, digits, `-`, `_` and `.`, 1 to 64 characters.
     * @param key Private key. Its type must match @p alg.
     * @param alg Algorithm bound to the key: EdDSA needs an Ed25519 key, ES256 an EC P-256 key, RS256 and PS256 an RSA key.
     * @return Success, or `InvalidConfiguration` for a bad kid or a duplicate, or `InvalidKey` for a key of the wrong type.
     */
    TokenResult<void> addKey(std::string kid, TK4CPP::Crypto::PrivateKey key, Algorithm alg);

    /**
     * @brief Makes a registered key the one used for new tokens.
     * @param kid Key id of a registered key.
     * @return Success, or `UnknownKeyId` when no such key was registered.
     */
    TokenResult<void> setActiveKey(std::string_view kid);

    /**
     * @brief Returns the issuer this signer writes to `iss`.
     * @return The issuer string.
     */
    const std::string& issuer() const noexcept { return issuer_; }

    /**
     * @brief Issues a signed token.
     *
     * @param claims Subject, audience and roles. A non-empty tokenId is kept; an empty one is replaced
     *        by a fresh 128-bit random identifier.
     * @param lifetime Time between @p now and `exp`. Must be positive and at most kMaxTokenLifetime.
     * @param now Issue time, written to `iat` and `nbf`.
     * @return The compact serialization (`header.payload.signature`), or `InvalidConfiguration` when no key is
     *         active or a claim is missing, or `InternalFailure` when the signature cannot be made.
     */
    TokenResult<std::string> issue(const Claims& claims, std::chrono::seconds lifetime, TimePoint now) const;

private:
    struct Entry {
        TK4CPP::Crypto::PrivateKey key;
        Algorithm alg;
    };

    explicit Signer(std::string issuer) : issuer_(std::move(issuer)) {}

    std::string issuer_;
    std::map<std::string, Entry, std::less<>> keys_;
    std::optional<std::string> activeKid_;
};

/**
 * @brief Options of a Verifier.
 */
struct TK4CPP_JWT_EXPORT VerifierOptions {
    std::string issuer;                                 ///< Required `iss`. Must be non-empty.
    std::string audience;                               ///< Required member of `aud`. Must be non-empty.
    std::chrono::seconds clockSkew{std::chrono::seconds{30}}; ///< Tolerance on `exp`, `nbf` and `iat`. Zero to 300 s.
};

/**
 * @brief Checks tokens against registered public keys.
 *
 * @details
 * Keys can be added and removed at any time. verify(), addKey() and removeKey() are safe to call from
 * different threads at once. setRevocationList() must be called before the Verifier is shared.
 */
class TK4CPP_JWT_EXPORT Verifier {
public:
    /**
     * @brief Creates a verifier.
     * @param options Issuer, audience and clock skew. See VerifierOptions.
     * @return The verifier, or `InvalidConfiguration` for empty values or a skew out of range.
     */
    static TokenResult<Verifier> create(VerifierOptions options);

    /**
     * @brief Registers a public key under a key id, bound to one algorithm.
     *
     * @param kid Key id that tokens must carry in their `kid` header.
     * @param key Public key. Its type must match @p alg.
     * @param alg Algorithm bound to the key. A token signed with any other algorithm is refused.
     * @return Success, or `InvalidConfiguration` for a bad or duplicate kid, or `InvalidKey` for a key of the wrong type.
     */
    TokenResult<void> addKey(std::string kid, TK4CPP::Crypto::PublicKey key, Algorithm alg);

    /**
     * @brief Removes the public key registered under a key id.
     *
     * @details Tokens signed with that key are refused from the next verify() call on. Verifications already in
     * progress on other threads finish with the key they started with.
     *
     * @param kid Key id to remove.
     * @return `true` when a key was removed, `false` when no key had that id.
     */
    bool removeKey(std::string_view kid);

    /**
     * @brief Attaches a revocation list. Tokens whose `jti` is listed are refused.
     * @param list Shared list. Pass nullptr to remove the check.
     */
    void setRevocationList(std::shared_ptr<RevocationList> list);

    /**
     * @brief Verifies a token and returns its claims.
     *
     * @details
     * Checks, in order: the compact structure; the `typ` header is `JWT`; the `kid` names a key; the `alg` header
     * equals the algorithm bound to that key; the signature; the presence of every required claim; `iss`; `aud`;
     * `exp`, `nbf` and `iat` against @p now with the clock skew; and the revocation list.
     *
     * @param token Compact serialization.
     * @param now Time of the check. Pass the current time, or a fixed time in tests.
     * @return The claims, or the first failed check.
     */
    TokenResult<Claims> verify(std::string_view token, TimePoint now) const;

private:
    struct Entry {
        TK4CPP::Crypto::PublicKey key;
        Algorithm alg;
    };

    Verifier(VerifierOptions options) : options_(std::move(options)) {}

    using KeyMap = std::map<std::string, Entry, std::less<>>;

    VerifierOptions options_;
    /// Immutable snapshot of the keys. addKey() and removeKey() publish a new map; verify() reads one snapshot.
    std::shared_ptr<const KeyMap> keys_ = std::make_shared<const KeyMap>();
    std::shared_ptr<RevocationList> revoked_;
    /// Serialises writers and the snapshot copy in verify(). Behind a pointer so that Verifier stays movable.
    std::unique_ptr<std::mutex> keysMutex_ = std::make_unique<std::mutex>();
};

/**
 * @brief Set of revoked token identifiers. Entries expire with their token and can then be purged.
 *
 * @details
 * The list is in memory only. A restart forgets it, so a deployment that needs revocation to survive restarts
 * must persist the entries itself and feed them back through revoke(). All methods are thread-safe.
 */
class TK4CPP_JWT_EXPORT RevocationList {
public:
    /**
     * @brief Refuses a token identifier until @p expiresAt.
     * @param tokenId `jti` of the token to refuse. Must be non-empty.
     * @param expiresAt `exp` of that token. The entry can be purged after this time.
     */
    void revoke(std::string tokenId, TimePoint expiresAt);

    /**
     * @brief Tells whether a token identifier is revoked.
     * @param tokenId `jti` to look up.
     * @return `true` when the identifier was revoked and its expiry is still in the future at @p now.
     */
    bool isRevoked(std::string_view tokenId, TimePoint now) const;

    /**
     * @brief Removes entries whose tokens have already expired.
     * @param now Current time.
     * @return The number of entries removed.
     */
    std::size_t purgeExpired(TimePoint now);

    /**
     * @brief Number of entries currently held, expired or not.
     * @return The entry count.
     */
    std::size_t size() const;

private:
    mutable std::mutex mutex_;
    std::map<std::string, TimePoint, std::less<>> entries_;
};

} // namespace TK4CPP::JWT
