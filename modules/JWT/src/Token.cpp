/**
 * @file Token.cpp
 * @brief Implementation of the asymmetric JWT API: Signer, Verifier and RevocationList.
 *
 * @details
 * Signing and verification go through TK4CPP::Crypto (Ed25519, ECDSA P-256, RSA). jwt-cpp handles only the
 * JWS serialization: it builds the header and payload, and it decodes a token into segments. It never verifies
 * a signature in this file, because the Verifier checks the signature itself, with the key bound to the `kid`.
 *
 * @see include/TK4CPP/JWT/Token.h
 */
#include "TK4CPP/JWT/Token.h"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <set>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "TK4CPP/Crypto/Crypto.h"
// picojson must stay out of this module. jwt.h defines PICOJSON_USE_INT64 before including its copy of picojson,
// while the TK4CPP::JSON picojson backend does not, so the two definitions of picojson::value differ in layout
// (an ODR violation that makes token signing throw when a program also uses TK4CPP::JSON). JWT_DISABLE_PICOJSON
// keeps that copy out, and the nlohmann-json traits, which are vendored, replace it.
#define JWT_DISABLE_PICOJSON
#include "jwt-cpp/jwt.h"
#include "jwt-cpp/traits/nlohmann-json/defaults.h"

namespace TK4CPP::JWT {

namespace {

using Crypto::KeyType;
using Crypto::SignatureScheme;

constexpr std::size_t kMaxKidLength = 64;
constexpr std::size_t kMaxIssuerLength = 256;
constexpr std::size_t kTokenIdBytes = 16;
constexpr std::chrono::seconds kMaxClockSkew{300};

TokenError tokenError(TokenErrorCode code, std::string message) {
    return TokenError{code, std::move(message)};
}

/// Key ids are short and printable, so they stay safe in headers, logs and file names.
bool validKid(std::string_view kid) {
    if (kid.empty() || kid.size() > kMaxKidLength) {
        return false;
    }
    return std::all_of(kid.begin(), kid.end(), [](char c) {
        const bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        return alnum || c == '-' || c == '_' || c == '.';
    });
}

std::span<const std::byte> bytesOf(std::string_view text) {
    return {reinterpret_cast<const std::byte*>(text.data()), text.size()};
}

std::string hexOf(std::span<const std::byte> bytes) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const std::byte b : bytes) {
        const auto v = static_cast<unsigned>(b);
        out += kDigits[v >> 4];
        out += kDigits[v & 0x0F];
    }
    return out;
}

/// Maps a Crypto failure to the JWT error space. Key and format problems stay visible; the rest is internal.
TokenError fromCrypto(const Crypto::Error& error) {
    switch (error.code) {
        case Crypto::ErrorCode::InvalidKey:
        case Crypto::ErrorCode::InvalidFormat:
        case Crypto::ErrorCode::UnsupportedScheme:
            return tokenError(TokenErrorCode::InvalidKey, error.message);
        default:
            return tokenError(TokenErrorCode::InternalFailure, error.message);
    }
}

/**
 * @brief Algorithm adapter that lets jwt-cpp's builder sign with TK4CPP::Crypto.
 *
 * @details
 * The adapter only signs. jwt-cpp calls sign() with the header and payload text and places the result
 * in the third segment. It keeps a copy of the private key, which shares its material with the caller's copy.
 */
class SigningAlgorithm {
public:
    SigningAlgorithm(Algorithm alg, Crypto::PrivateKey key) : alg_(alg), key_(std::move(key)) {}

    /// @return The JOSE algorithm name written to the `alg` header.
    std::string name() const { return std::string(toString(alg_)); }

    /**
     * @brief Signs the signing input.
     * @param data `base64url(header) "." base64url(payload)`.
     * @param ec Set to `signature_generation_error::signfinal_failed` when Crypto cannot sign.
     * @return The raw signature bytes. Empty on failure.
     */
    std::string sign(const std::string& data, std::error_code& ec) const {
        ec.clear();
        auto signature = Crypto::sign(schemeOf(alg_), key_, bytesOf(data));
        if (!signature) {
            ec = jwt::error::signature_generation_error::signfinal_failed;
            return {};
        }
        return std::string(reinterpret_cast<const char*>(signature->data()), signature->size());
    }

private:
    Algorithm alg_;
    Crypto::PrivateKey key_;
};

} // namespace

// ---- Algorithms -------------------------------------------------------------------------------

std::string_view toString(Algorithm alg) noexcept {
    switch (alg) {
        case Algorithm::EdDSA: return "EdDSA";
        case Algorithm::ES256: return "ES256";
        case Algorithm::RS256: return "RS256";
        case Algorithm::PS256: return "PS256";
    }
    return "Unknown";
}

std::optional<Algorithm> algorithmFromName(std::string_view name) noexcept {
    if (name == "EdDSA") return Algorithm::EdDSA;
    if (name == "ES256") return Algorithm::ES256;
    if (name == "RS256") return Algorithm::RS256;
    if (name == "PS256") return Algorithm::PS256;
    return std::nullopt;  // includes "none" and HS256, which this API never accepts.
}

SignatureScheme schemeOf(Algorithm alg) noexcept {
    switch (alg) {
        case Algorithm::EdDSA: return SignatureScheme::Ed25519;
        case Algorithm::ES256: return SignatureScheme::EcdsaP256Sha256;
        case Algorithm::RS256: return SignatureScheme::RsaPkcs1v15Sha256;
        case Algorithm::PS256: return SignatureScheme::RsaPssSha256;
    }
    return SignatureScheme::Ed25519;
}

namespace {

/// True when a key of type @p type can be used with @p alg.
bool keyMatches(Algorithm alg, KeyType type) {
    return Crypto::isCompatible(schemeOf(alg), type);
}

} // namespace

// ---- Signer -----------------------------------------------------------------------------------

TokenResult<Signer> Signer::create(std::string issuer) {
    if (issuer.empty() || issuer.size() > kMaxIssuerLength) {
        return std::unexpected(tokenError(TokenErrorCode::InvalidConfiguration,
                                          "issuer must be between 1 and 256 characters"));
    }
    return Signer(std::move(issuer));
}

TokenResult<void> Signer::addKey(std::string kid, Crypto::PrivateKey key, Algorithm alg) {
    if (!validKid(kid)) {
        return std::unexpected(tokenError(TokenErrorCode::InvalidConfiguration,
                                          "kid must be 1 to 64 letters, digits, '-', '_' or '.'"));
    }
    if (keys_.contains(kid)) {
        return std::unexpected(tokenError(TokenErrorCode::InvalidConfiguration, "kid is already registered"));
    }
    if (key.empty()) {
        return std::unexpected(tokenError(TokenErrorCode::InvalidKey, "private key is empty"));
    }
    if (!keyMatches(alg, key.type())) {
        return std::unexpected(tokenError(TokenErrorCode::InvalidKey,
                                          std::string("a ") + std::string(Crypto::toString(key.type())) +
                                              " key cannot be used with " + std::string(toString(alg))));
    }
    if (!activeKid_) {
        activeKid_ = kid;
    }
    keys_.emplace(std::move(kid), Entry{std::move(key), alg});
    return {};
}

TokenResult<void> Signer::setActiveKey(std::string_view kid) {
    if (!keys_.contains(kid)) {
        return std::unexpected(tokenError(TokenErrorCode::UnknownKeyId, "no key is registered under this kid"));
    }
    activeKid_ = std::string(kid);
    return {};
}

TokenResult<std::string> Signer::issue(const Claims& claims, std::chrono::seconds lifetime, TimePoint now) const {
    if (!activeKid_) {
        return std::unexpected(tokenError(TokenErrorCode::InvalidConfiguration, "no active signing key"));
    }
    if (lifetime <= std::chrono::seconds{0} || lifetime > kMaxTokenLifetime) {
        return std::unexpected(tokenError(TokenErrorCode::InvalidConfiguration,
                                          "lifetime must be positive and at most 24 hours"));
    }
    if (claims.subject.empty()) {
        return std::unexpected(tokenError(TokenErrorCode::MissingClaim, "subject is required"));
    }
    if (claims.audience.empty()) {
        return std::unexpected(tokenError(TokenErrorCode::MissingClaim, "audience is required"));
    }

    std::string tokenId = claims.tokenId;
    if (tokenId.empty()) {
        auto random = Crypto::randomBytes(kTokenIdBytes);
        if (!random) {
            return std::unexpected(fromCrypto(random.error()));
        }
        tokenId = hexOf(*random);
    }

    const std::string& kid = *activeKid_;
    const Entry& entry = keys_.at(kid);

    auto builder = jwt::create();
    builder.set_type("JWT")
        .set_key_id(kid)
        .set_issuer(issuer_)
        .set_subject(claims.subject)
        .set_id(tokenId)
        .set_issued_at(now)
        .set_not_before(now)
        .set_expires_at(now + lifetime)
        .set_payload_claim("aud", jwt::claim(claims.audience.begin(), claims.audience.end()))
        .set_payload_claim("roles", jwt::claim(claims.roles.begin(), claims.roles.end()));

    std::error_code ec;
    std::string token = builder.sign(SigningAlgorithm(entry.alg, entry.key), ec);
    if (ec) {
        return std::unexpected(tokenError(TokenErrorCode::InternalFailure, "signing failed: " + ec.message()));
    }
    return token;
}

// ---- Verifier ---------------------------------------------------------------------------------

TokenResult<Verifier> Verifier::create(VerifierOptions options) {
    if (options.issuer.empty() || options.issuer.size() > kMaxIssuerLength) {
        return std::unexpected(tokenError(TokenErrorCode::InvalidConfiguration,
                                          "issuer must be between 1 and 256 characters"));
    }
    if (options.audience.empty()) {
        return std::unexpected(tokenError(TokenErrorCode::InvalidConfiguration, "audience must not be empty"));
    }
    if (options.clockSkew < std::chrono::seconds{0} || options.clockSkew > kMaxClockSkew) {
        return std::unexpected(tokenError(TokenErrorCode::InvalidConfiguration,
                                          "clock skew must be between 0 and 300 seconds"));
    }
    return Verifier(std::move(options));
}

TokenResult<void> Verifier::addKey(std::string kid, Crypto::PublicKey key, Algorithm alg) {
    std::lock_guard keysLock(*keysMutex_);
    if (!validKid(kid)) {
        return std::unexpected(tokenError(TokenErrorCode::InvalidConfiguration,
                                          "kid must be 1 to 64 letters, digits, '-', '_' or '.'"));
    }
    if (keys_->contains(kid)) {
        return std::unexpected(tokenError(TokenErrorCode::InvalidConfiguration, "kid is already registered"));
    }
    if (key.empty()) {
        return std::unexpected(tokenError(TokenErrorCode::InvalidKey, "public key is empty"));
    }
    if (!keyMatches(alg, key.type())) {
        return std::unexpected(tokenError(TokenErrorCode::InvalidKey,
                                          std::string("a ") + std::string(Crypto::toString(key.type())) +
                                              " key cannot be used with " + std::string(toString(alg))));
    }
    auto next = std::make_shared<KeyMap>(*keys_);
    next->emplace(std::move(kid), Entry{std::move(key), alg});
    keys_ = std::move(next);
    return {};
}

bool Verifier::removeKey(std::string_view kid) {
    std::lock_guard keysLock(*keysMutex_);
    if (!keys_->contains(kid)) return false;
    auto next = std::make_shared<KeyMap>(*keys_);
    next->erase(next->find(kid));
    keys_ = std::move(next);
    return true;
}

void Verifier::setRevocationList(std::shared_ptr<RevocationList> list) {
    revoked_ = std::move(list);
}

TokenResult<Claims> Verifier::verify(std::string_view token, TimePoint now) const {
    // The lock is held only to copy the snapshot, so a removeKey() waiting for it is never starved by verifications.
    std::shared_ptr<const KeyMap> keys;
    {
        std::lock_guard keysLock(*keysMutex_);
        keys = keys_;
    }
    // Exactly two dots: header, payload, signature.
    const std::size_t firstDot = token.find('.');
    const std::size_t secondDot = firstDot == std::string_view::npos ? std::string_view::npos
                                                                     : token.find('.', firstDot + 1);
    if (secondDot == std::string_view::npos || token.find('.', secondDot + 1) != std::string_view::npos) {
        return std::unexpected(tokenError(TokenErrorCode::MalformedToken, "token must have three segments"));
    }
    const std::string_view signingInput = token.substr(0, secondDot);

    try {
        const auto decoded = jwt::decode(std::string(token));

        if (!decoded.has_header_claim("typ") || decoded.get_type() != "JWT") {
            return std::unexpected(tokenError(TokenErrorCode::MalformedToken, "typ header must be JWT"));
        }
        if (!decoded.has_key_id()) {
            return std::unexpected(tokenError(TokenErrorCode::UnknownKeyId, "token has no kid header"));
        }
        const std::string kid = decoded.get_key_id();
        const auto found = keys->find(kid);
        if (found == keys->end()) {
            return std::unexpected(tokenError(TokenErrorCode::UnknownKeyId, "no key is registered under this kid"));
        }
        if (!decoded.has_algorithm()) {
            return std::unexpected(tokenError(TokenErrorCode::MalformedToken, "token has no alg header"));
        }

        // The algorithm comes from the key registration. The header only has to agree with it.
        const std::string algName = decoded.get_algorithm();
        const auto parsed = algorithmFromName(algName);
        if (!parsed) {
            return std::unexpected(tokenError(TokenErrorCode::UnsupportedAlgorithm,
                                              "alg header is not supported: " + algName));
        }
        if (*parsed != found->second.alg) {
            return std::unexpected(tokenError(TokenErrorCode::AlgorithmKeyMismatch,
                                              "alg header does not match the algorithm of this kid"));
        }

        const std::string signature = decoded.get_signature();
        auto verified = Crypto::verify(schemeOf(found->second.alg), found->second.key, bytesOf(signingInput),
                                       bytesOf(signature));
        if (!verified) {
            return std::unexpected(fromCrypto(verified.error()));
        }
        if (!*verified) {
            return std::unexpected(tokenError(TokenErrorCode::InvalidSignature, "signature does not match"));
        }

        for (const char* required : {"iss", "sub", "aud", "jti", "iat", "nbf", "exp"}) {
            if (!decoded.has_payload_claim(required)) {
                return std::unexpected(tokenError(TokenErrorCode::MissingClaim,
                                                  std::string("required claim is missing: ") + required));
            }
        }

        Claims claims;
        claims.issuer = decoded.get_issuer();
        if (claims.issuer != options_.issuer) {
            return std::unexpected(tokenError(TokenErrorCode::WrongIssuer, "iss is not the expected issuer"));
        }
        claims.subject = decoded.get_subject();

        const auto audience = decoded.get_audience();
        if (!audience.contains(options_.audience)) {
            return std::unexpected(tokenError(TokenErrorCode::WrongAudience,
                                              "aud does not include the expected audience"));
        }
        claims.audience.assign(audience.begin(), audience.end());

        claims.tokenId = decoded.get_id();
        claims.issuedAt = decoded.get_issued_at();
        claims.notBefore = decoded.get_not_before();
        claims.expiresAt = decoded.get_expires_at();

        const auto skew = options_.clockSkew;
        if (now > claims.expiresAt + skew) {
            return std::unexpected(tokenError(TokenErrorCode::Expired, "token has expired"));
        }
        if (now + skew < claims.notBefore) {
            return std::unexpected(tokenError(TokenErrorCode::NotYetValid, "token is not valid yet"));
        }
        if (now + skew < claims.issuedAt) {
            return std::unexpected(tokenError(TokenErrorCode::NotYetValid, "token was issued in the future"));
        }

        if (revoked_ && revoked_->isRevoked(claims.tokenId, now)) {
            return std::unexpected(tokenError(TokenErrorCode::Revoked, "token has been revoked"));
        }

        if (decoded.has_payload_claim("roles")) {
            for (const auto& role : decoded.get_payload_claim("roles").as_array()) {
                claims.roles.push_back(jwt::basic_claim<jwt::traits::nlohmann_json>(role).as_string());
            }
        }
        return claims;
    } catch (const std::exception& e) {
        // jwt-cpp throws on malformed base64url, JSON or claim types. Those are the caller's bad input.
        return std::unexpected(tokenError(TokenErrorCode::MalformedToken, e.what()));
    }
}

// ---- RevocationList ---------------------------------------------------------------------------

void RevocationList::revoke(std::string tokenId, TimePoint expiresAt) {
    std::lock_guard lock(mutex_);
    entries_[std::move(tokenId)] = expiresAt;
}

bool RevocationList::isRevoked(std::string_view tokenId, TimePoint now) const {
    std::lock_guard lock(mutex_);
    const auto found = entries_.find(tokenId);
    return found != entries_.end() && now <= found->second;
}

std::size_t RevocationList::purgeExpired(TimePoint now) {
    std::lock_guard lock(mutex_);
    std::size_t removed = 0;
    for (auto it = entries_.begin(); it != entries_.end();) {
        if (now > it->second) {
            it = entries_.erase(it);
            ++removed;
        } else {
            ++it;
        }
    }
    return removed;
}

std::size_t RevocationList::size() const {
    std::lock_guard lock(mutex_);
    return entries_.size();
}

} // namespace TK4CPP::JWT
