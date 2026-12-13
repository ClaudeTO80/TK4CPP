/**
 * @file TokenTest.cpp
 * @brief GoogleTest suite for the asymmetric JWT API (Signer, Verifier, RevocationList).
 *
 * @details
 * Tokens are issued through Signer and checked through Verifier. The rejection tests build tokens by hand: they
 * sign a header and payload with TK4CPP::Crypto, or they keep a valid signature and change one part, so each
 * check of Verifier::verify() is exercised on its own.
 *
 * Tokens issued by this module were also checked against Python's `cryptography` package (Ed25519, ECDSA P-256,
 * RSA PKCS#1 and PSS) outside this suite, as part of the interoperability check described in the module notes.
 *
 * @see include/TK4CPP/JWT/Token.h
 */
#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <stdexcept>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <atomic>
#include <thread>

#include <unistd.h>

#include "TK4CPP/Crypto/Crypto.h"
#include "TK4CPP/JWT/Token.h"

namespace jwtns = TK4CPP::JWT;
namespace crypto = TK4CPP::Crypto;
using namespace std::chrono_literals;

namespace {

constexpr std::string_view kIssuer = "peacock-dispatcher";
constexpr std::string_view kAudience = "peacock-agent";

/// Fixed reference time, so no test depends on the wall clock.
const jwtns::TimePoint kNow = jwtns::TimePoint{} + std::chrono::seconds{1800000000};

std::span<const std::byte> bytesOf(std::string_view text) {
    return {reinterpret_cast<const std::byte*>(text.data()), text.size()};
}

std::string stringOf(std::span<const std::byte> bytes) {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

/// Unpadded base64url, RFC 7515 section 2.
std::string base64url(std::string_view raw) {
    static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    std::size_t i = 0;
    const auto at = [&](std::size_t k) { return static_cast<std::uint32_t>(static_cast<unsigned char>(raw[k])); };
    for (; i + 3 <= raw.size(); i += 3) {
        const std::uint32_t v = (at(i) << 16) | (at(i + 1) << 8) | at(i + 2);
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
        out += kAlphabet[(v >> 6) & 63];
        out += kAlphabet[v & 63];
    }
    const std::size_t rest = raw.size() - i;
    if (rest == 1) {
        const std::uint32_t v = at(i) << 16;
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
    } else if (rest == 2) {
        const std::uint32_t v = (at(i) << 16) | (at(i + 1) << 8);
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
        out += kAlphabet[(v >> 6) & 63];
    }
    return out;
}

/// Builds `header.payload.signature` from JSON texts, signed with @p key under @p scheme.
std::string craftToken(std::string_view headerJson, std::string_view payloadJson,
                       const crypto::PrivateKey& key, crypto::SignatureScheme scheme) {
    const std::string signingInput = base64url(headerJson) + "." + base64url(payloadJson);
    const auto signature = crypto::sign(scheme, key, bytesOf(signingInput));
    if (!signature) {
        ADD_FAILURE() << "test signing failed: " << signature.error().message;
        return {};
    }
    return signingInput + "." + base64url(stringOf(*signature));
}

/// Splits a compact token into its three segments.
std::vector<std::string> segments(const std::string& token) {
    std::vector<std::string> out;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= token.size(); ++i) {
        if (i == token.size() || token[i] == '.') {
            out.push_back(token.substr(start, i - start));
            start = i + 1;
        }
    }
    return out;
}

template <class T, class E>
T expectOk(std::expected<T, E> result) {
    if (!result) {
        throw std::runtime_error("unexpected error: " + result.error().message);
    }
    return std::move(*result);
}

/// Keys shared by the suite. Generated once: RSA generation is the slow part.
class TokenSuite : public ::testing::Test {
protected:
    static void SetUpTestSuite() {
        ed = std::make_unique<crypto::PrivateKey>(expectOk(crypto::generatePrivateKey(crypto::KeyType::Ed25519)));
        ec = std::make_unique<crypto::PrivateKey>(expectOk(crypto::generatePrivateKey(crypto::KeyType::EcP256)));
        rsa = std::make_unique<crypto::PrivateKey>(expectOk(crypto::generatePrivateKey(crypto::KeyType::Rsa, 2048)));
    }

    static void TearDownTestSuite() {
        ed.reset();
        ec.reset();
        rsa.reset();
    }

    /// Signer with one key per algorithm, the EdDSA key active.
    static jwtns::Signer makeSigner() {
        auto signer = expectOk(jwtns::Signer::create(std::string(kIssuer)));
        EXPECT_TRUE(signer.addKey("ed-1", *ed, jwtns::Algorithm::EdDSA).has_value());
        EXPECT_TRUE(signer.addKey("ec-1", *ec, jwtns::Algorithm::ES256).has_value());
        EXPECT_TRUE(signer.addKey("rsa-1", *rsa, jwtns::Algorithm::RS256).has_value());
        EXPECT_TRUE(signer.addKey("rsa-ps", *rsa, jwtns::Algorithm::PS256).has_value());
        return signer;
    }

    /// Verifier that trusts the public halves of the suite keys, bound to the same algorithms.
    static jwtns::Verifier makeVerifier(std::string issuer = std::string(kIssuer),
                                        std::string audience = std::string(kAudience),
                                        std::chrono::seconds skew = 30s) {
        auto verifier = expectOk(jwtns::Verifier::create({std::move(issuer), std::move(audience), skew}));
        auto edPub = expectOk(ed->publicKey());
        auto ecPub = expectOk(ec->publicKey());
        auto rsaPub = expectOk(rsa->publicKey());
        EXPECT_TRUE(verifier.addKey("ed-1", edPub, jwtns::Algorithm::EdDSA).has_value());
        EXPECT_TRUE(verifier.addKey("ec-1", ecPub, jwtns::Algorithm::ES256).has_value());
        EXPECT_TRUE(verifier.addKey("rsa-1", rsaPub, jwtns::Algorithm::RS256).has_value());
        EXPECT_TRUE(verifier.addKey("rsa-ps", rsaPub, jwtns::Algorithm::PS256).has_value());
        return verifier;
    }

    static jwtns::Claims sampleClaims() {
        jwtns::Claims claims;
        claims.subject = "mario.rossi";
        claims.audience = {std::string(kAudience)};
        claims.roles = {"operator", "admin"};
        return claims;
    }

    static std::unique_ptr<crypto::PrivateKey> ed;
    static std::unique_ptr<crypto::PrivateKey> ec;
    static std::unique_ptr<crypto::PrivateKey> rsa;
};

std::unique_ptr<crypto::PrivateKey> TokenSuite::ed;
std::unique_ptr<crypto::PrivateKey> TokenSuite::ec;
std::unique_ptr<crypto::PrivateKey> TokenSuite::rsa;

/// Payload JSON with every required claim, valid at kNow.
std::string validPayload(std::string_view jti = "t-1") {
    return std::string(R"({"iss":")") + std::string(kIssuer) + R"(","sub":"mario.rossi","aud":[")" +
           std::string(kAudience) + R"("],"jti":")" + std::string(jti) +
           R"(","iat":1800000000,"nbf":1800000000,"exp":1800000600,"roles":["operator"]})";
}

} // namespace

// ---- Algorithm names and schemes --------------------------------------------------------------

TEST(TokenAlgorithms, NamesRoundTripAndUnsafeNamesAreRefused) {
    EXPECT_EQ(jwtns::toString(jwtns::Algorithm::EdDSA), "EdDSA");
    EXPECT_EQ(jwtns::toString(jwtns::Algorithm::ES256), "ES256");
    EXPECT_EQ(jwtns::algorithmFromName("RS256"), jwtns::Algorithm::RS256);
    EXPECT_EQ(jwtns::algorithmFromName("PS256"), jwtns::Algorithm::PS256);
    EXPECT_FALSE(jwtns::algorithmFromName("none").has_value());
    EXPECT_FALSE(jwtns::algorithmFromName("HS256").has_value());
    EXPECT_FALSE(jwtns::algorithmFromName("").has_value());
}

TEST(TokenAlgorithms, EachAlgorithmMapsToItsCryptoScheme) {
    EXPECT_EQ(jwtns::schemeOf(jwtns::Algorithm::EdDSA), crypto::SignatureScheme::Ed25519);
    EXPECT_EQ(jwtns::schemeOf(jwtns::Algorithm::ES256), crypto::SignatureScheme::EcdsaP256Sha256);
    EXPECT_EQ(jwtns::schemeOf(jwtns::Algorithm::RS256), crypto::SignatureScheme::RsaPkcs1v15Sha256);
    EXPECT_EQ(jwtns::schemeOf(jwtns::Algorithm::PS256), crypto::SignatureScheme::RsaPssSha256);
}

// ---- Issue and verify -------------------------------------------------------------------------

TEST_F(TokenSuite, EveryAlgorithmIssuesAndVerifies) {
    auto signer = makeSigner();
    auto verifier = makeVerifier();

    for (const char* kid : {"ed-1", "ec-1", "rsa-1", "rsa-ps"}) {
        ASSERT_TRUE(signer.setActiveKey(kid).has_value()) << kid;
        const std::string token = expectOk(signer.issue(sampleClaims(), 10min, kNow));
        ASSERT_EQ(segments(token).size(), 3u) << kid;

        const auto claims = verifier.verify(token, kNow);
        ASSERT_TRUE(claims.has_value()) << kid << ": " << claims.error().message;
        EXPECT_EQ(claims->subject, "mario.rossi");
        EXPECT_EQ(claims->issuer, kIssuer);
        EXPECT_EQ(claims->roles, (std::vector<std::string>{"operator", "admin"}));
        EXPECT_EQ(claims->audience, (std::vector<std::string>{std::string(kAudience)}));
        EXPECT_EQ(claims->issuedAt, kNow);
        EXPECT_EQ(claims->notBefore, kNow);
        EXPECT_EQ(claims->expiresAt, kNow + 10min);
        EXPECT_EQ(claims->tokenId.size(), 32u);  // 16 random bytes in hex
    }
}

TEST_F(TokenSuite, TokenIdsAreFreshAndKeptWhenGiven) {
    auto signer = makeSigner();
    auto verifier = makeVerifier();
    const std::string a = expectOk(signer.issue(sampleClaims(), 5min, kNow));
    const std::string b = expectOk(signer.issue(sampleClaims(), 5min, kNow));
    EXPECT_NE(expectOk(verifier.verify(a, kNow)).tokenId, expectOk(verifier.verify(b, kNow)).tokenId);

    auto claims = sampleClaims();
    claims.tokenId = "caller-chosen";
    const std::string c = expectOk(signer.issue(claims, 5min, kNow));
    EXPECT_EQ(expectOk(verifier.verify(c, kNow)).tokenId, "caller-chosen");
}

TEST_F(TokenSuite, NoRolesMeansEmptyRoleList) {
    auto signer = makeSigner();
    auto verifier = makeVerifier();
    auto claims = sampleClaims();
    claims.roles.clear();
    const std::string token = expectOk(signer.issue(claims, 5min, kNow));
    EXPECT_TRUE(expectOk(verifier.verify(token, kNow)).roles.empty());
}

TEST_F(TokenSuite, IssueRejectsMissingClaimsAndBadLifetimes) {
    auto signer = makeSigner();
    auto noSubject = sampleClaims();
    noSubject.subject.clear();
    EXPECT_EQ(signer.issue(noSubject, 5min, kNow).error().code, jwtns::TokenErrorCode::MissingClaim);

    auto noAudience = sampleClaims();
    noAudience.audience.clear();
    EXPECT_EQ(signer.issue(noAudience, 5min, kNow).error().code, jwtns::TokenErrorCode::MissingClaim);

    EXPECT_EQ(signer.issue(sampleClaims(), 0s, kNow).error().code, jwtns::TokenErrorCode::InvalidConfiguration);
    EXPECT_EQ(signer.issue(sampleClaims(), jwtns::kMaxTokenLifetime + 1s, kNow).error().code,
              jwtns::TokenErrorCode::InvalidConfiguration);
}

TEST_F(TokenSuite, SignerWithoutKeyCannotIssue) {
    auto signer = expectOk(jwtns::Signer::create(std::string(kIssuer)));
    EXPECT_EQ(signer.issue(sampleClaims(), 5min, kNow).error().code, jwtns::TokenErrorCode::InvalidConfiguration);
}

// ---- Key registration -------------------------------------------------------------------------

TEST_F(TokenSuite, KeyMustMatchItsAlgorithm) {
    auto signer = expectOk(jwtns::Signer::create(std::string(kIssuer)));
    const auto mismatch = signer.addKey("bad", *ec, jwtns::Algorithm::EdDSA);
    ASSERT_FALSE(mismatch.has_value());
    EXPECT_EQ(mismatch.error().code, jwtns::TokenErrorCode::InvalidKey);

    auto verifier = expectOk(jwtns::Verifier::create({std::string(kIssuer), std::string(kAudience), 30s}));
    auto ecPub = expectOk(ec->publicKey());
    EXPECT_EQ(verifier.addKey("bad", ecPub, jwtns::Algorithm::RS256).error().code, jwtns::TokenErrorCode::InvalidKey);
}

TEST_F(TokenSuite, KidsAreValidatedAndUnique) {
    auto signer = expectOk(jwtns::Signer::create(std::string(kIssuer)));
    EXPECT_EQ(signer.addKey("has space", *ed, jwtns::Algorithm::EdDSA).error().code,
              jwtns::TokenErrorCode::InvalidConfiguration);
    EXPECT_EQ(signer.addKey("", *ed, jwtns::Algorithm::EdDSA).error().code,
              jwtns::TokenErrorCode::InvalidConfiguration);
    EXPECT_TRUE(signer.addKey("k1", *ed, jwtns::Algorithm::EdDSA).has_value());
    EXPECT_EQ(signer.addKey("k1", *ed, jwtns::Algorithm::EdDSA).error().code,
              jwtns::TokenErrorCode::InvalidConfiguration);
}

TEST_F(TokenSuite, KeyRotationKeepsOldTokensVerifiableUntilTheirKeyIsRemoved) {
    auto signer = makeSigner();  // ed-1 is active
    auto verifier = makeVerifier();
    const std::string old = expectOk(signer.issue(sampleClaims(), 5min, kNow));

    ASSERT_TRUE(signer.setActiveKey("ec-1").has_value());
    const std::string fresh = expectOk(signer.issue(sampleClaims(), 5min, kNow));
    EXPECT_TRUE(verifier.verify(old, kNow).has_value());
    EXPECT_TRUE(verifier.verify(fresh, kNow).has_value());

    EXPECT_EQ(signer.setActiveKey("missing").error().code, jwtns::TokenErrorCode::UnknownKeyId);
}

TEST_F(TokenSuite, ClockSkewBoundsAreEnforced) {
    jwtns::VerifierOptions tooLoose{std::string(kIssuer), std::string(kAudience), 301s};
    EXPECT_EQ(jwtns::Verifier::create(tooLoose).error().code, jwtns::TokenErrorCode::InvalidConfiguration);
    jwtns::VerifierOptions negative{std::string(kIssuer), std::string(kAudience), -1s};
    EXPECT_EQ(jwtns::Verifier::create(negative).error().code, jwtns::TokenErrorCode::InvalidConfiguration);
    jwtns::VerifierOptions noAudience{std::string(kIssuer), "", 30s};
    EXPECT_EQ(jwtns::Verifier::create(noAudience).error().code, jwtns::TokenErrorCode::InvalidConfiguration);
}

// ---- Algorithm confusion and forgery ----------------------------------------------------------

TEST_F(TokenSuite, UnsafeAlgorithmHeadersAreRefused) {
    auto verifier = makeVerifier();
    const std::string payload = validPayload();

    const std::string none = base64url(R"({"alg":"none","typ":"JWT","kid":"ed-1"})") + "." +
                             base64url(payload) + ".";
    EXPECT_EQ(verifier.verify(none, kNow).error().code, jwtns::TokenErrorCode::UnsupportedAlgorithm);

    // HS256 keyed with the public key bytes: the classic confusion attack.
    auto edPub = expectOk(ed->publicKey());
    const std::string pem = expectOk(edPub.toPem());
    const std::string signingInput = base64url(R"({"alg":"HS256","typ":"JWT","kid":"ed-1"})") + "." + base64url(payload);
    const auto mac = crypto::hmacSha256(bytesOf(pem), bytesOf(signingInput));
    ASSERT_TRUE(mac.has_value());
    const std::string hs = signingInput + "." + base64url(std::string(reinterpret_cast<const char*>(mac->data()), mac->size()));
    EXPECT_EQ(verifier.verify(hs, kNow).error().code, jwtns::TokenErrorCode::UnsupportedAlgorithm);
}

TEST_F(TokenSuite, HeaderAlgorithmMustBeTheOneBoundToTheKid) {
    // An RSA key signs a token that claims EdDSA under the Ed25519 kid: the key type cannot match, so it must fail.
    auto verifier = makeVerifier();
    const std::string token = craftToken(R"({"alg":"RS256","typ":"JWT","kid":"ed-1"})", validPayload(),
                                         *rsa, crypto::SignatureScheme::RsaPkcs1v15Sha256);
    EXPECT_EQ(verifier.verify(token, kNow).error().code, jwtns::TokenErrorCode::AlgorithmKeyMismatch);
}

TEST_F(TokenSuite, RsaPkcs1AndPssKeysAreNotInterchangeable) {
    // The same RSA key is registered once for RS256 and once for PS256 (rsa-1 and rsa-ps). A token signed with
    // PKCS#1 under kid rsa-ps must be refused, even though both kids name the same key material.
    auto verifier = makeVerifier();
    const std::string token = craftToken(R"({"alg":"RS256","typ":"JWT","kid":"rsa-ps"})", validPayload(),
                                         *rsa, crypto::SignatureScheme::RsaPkcs1v15Sha256);
    EXPECT_EQ(verifier.verify(token, kNow).error().code, jwtns::TokenErrorCode::AlgorithmKeyMismatch);
}

TEST_F(TokenSuite, UnknownOrMissingKidIsRefused) {
    auto verifier = makeVerifier();
    const std::string unknown = craftToken(R"({"alg":"EdDSA","typ":"JWT","kid":"nope"})", validPayload(),
                                           *ed, crypto::SignatureScheme::Ed25519);
    EXPECT_EQ(verifier.verify(unknown, kNow).error().code, jwtns::TokenErrorCode::UnknownKeyId);

    const std::string noKid = craftToken(R"({"alg":"EdDSA","typ":"JWT"})", validPayload(),
                                         *ed, crypto::SignatureScheme::Ed25519);
    EXPECT_EQ(verifier.verify(noKid, kNow).error().code, jwtns::TokenErrorCode::UnknownKeyId);
}

TEST_F(TokenSuite, TamperedPayloadFailsTheSignature) {
    auto signer = makeSigner();
    auto verifier = makeVerifier();
    const std::string token = expectOk(signer.issue(sampleClaims(), 5min, kNow));
    auto parts = segments(token);

    auto forged = sampleClaims();
    forged.roles = {"admin"};
    parts[1] = base64url(validPayload("forged"));  // same header, different payload, old signature
    std::string tampered = parts[0] + "." + parts[1] + "." + parts[2];
    EXPECT_EQ(verifier.verify(tampered, kNow).error().code, jwtns::TokenErrorCode::InvalidSignature);
}

TEST_F(TokenSuite, WrongKeyCannotVerify) {
    auto other = expectOk(crypto::generatePrivateKey(crypto::KeyType::Ed25519));
    auto signer = expectOk(jwtns::Signer::create(std::string(kIssuer)));
    ASSERT_TRUE(signer.addKey("ed-1", other, jwtns::Algorithm::EdDSA).has_value());
    const std::string token = expectOk(signer.issue(sampleClaims(), 5min, kNow));
    auto verifier = makeVerifier();  // trusts the suite's ed-1, a different key
    EXPECT_EQ(verifier.verify(token, kNow).error().code, jwtns::TokenErrorCode::InvalidSignature);
}

// ---- Structure and claims ---------------------------------------------------------------------

TEST_F(TokenSuite, MalformedStructureIsRefused) {
    auto verifier = makeVerifier();
    EXPECT_EQ(verifier.verify("", kNow).error().code, jwtns::TokenErrorCode::MalformedToken);
    EXPECT_EQ(verifier.verify("a.b", kNow).error().code, jwtns::TokenErrorCode::MalformedToken);
    EXPECT_EQ(verifier.verify("a.b.c.d", kNow).error().code, jwtns::TokenErrorCode::MalformedToken);
    EXPECT_EQ(verifier.verify("!!!.@@@.###", kNow).error().code, jwtns::TokenErrorCode::MalformedToken);
}

TEST_F(TokenSuite, WrongTypHeaderIsRefused) {
    auto verifier = makeVerifier();
    const std::string token = craftToken(R"({"alg":"EdDSA","typ":"JWS","kid":"ed-1"})", validPayload(),
                                         *ed, crypto::SignatureScheme::Ed25519);
    EXPECT_EQ(verifier.verify(token, kNow).error().code, jwtns::TokenErrorCode::MalformedToken);
}

TEST_F(TokenSuite, MissingRequiredClaimIsRefused) {
    auto verifier = makeVerifier();
    const std::string noJti = craftToken(
        R"({"alg":"EdDSA","typ":"JWT","kid":"ed-1"})",
        R"({"iss":"peacock-dispatcher","sub":"x","aud":["peacock-agent"],"iat":1800000000,"nbf":1800000000,"exp":1800000600})",
        *ed, crypto::SignatureScheme::Ed25519);
    const auto result = verifier.verify(noJti, kNow);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, jwtns::TokenErrorCode::MissingClaim);
}

TEST_F(TokenSuite, IssuerAndAudienceAreChecked) {
    auto signer = makeSigner();
    const std::string token = expectOk(signer.issue(sampleClaims(), 5min, kNow));

    auto otherIssuer = makeVerifier("someone-else", std::string(kAudience), 30s);
    EXPECT_EQ(otherIssuer.verify(token, kNow).error().code, jwtns::TokenErrorCode::WrongIssuer);

    auto otherAudience = makeVerifier(std::string(kIssuer), "another-service", 30s);
    EXPECT_EQ(otherAudience.verify(token, kNow).error().code, jwtns::TokenErrorCode::WrongAudience);
}

TEST_F(TokenSuite, ExpiryBoundaryUsesClockSkew) {
    auto signer = makeSigner();
    const std::string token = expectOk(signer.issue(sampleClaims(), 10min, kNow));
    auto verifier = makeVerifier(std::string(kIssuer), std::string(kAudience), 30s);

    EXPECT_TRUE(verifier.verify(token, kNow + 10min + 30s).has_value());   // exactly at exp + skew
    const auto late = verifier.verify(token, kNow + 10min + 31s);
    ASSERT_FALSE(late.has_value());
    EXPECT_EQ(late.error().code, jwtns::TokenErrorCode::Expired);
}

TEST_F(TokenSuite, NotYetValidIsRefused) {
    auto signer = makeSigner();
    const std::string token = expectOk(signer.issue(sampleClaims(), 10min, kNow));
    auto verifier = makeVerifier(std::string(kIssuer), std::string(kAudience), 0s);
    const auto early = verifier.verify(token, kNow - 1s);
    ASSERT_FALSE(early.has_value());
    EXPECT_EQ(early.error().code, jwtns::TokenErrorCode::NotYetValid);
}

TEST_F(TokenSuite, RevokedTokenIsRefusedUntilItsExpiry) {
    auto signer = makeSigner();
    auto verifier = makeVerifier();
    auto list = std::make_shared<jwtns::RevocationList>();
    verifier.setRevocationList(list);

    auto claims = sampleClaims();
    claims.tokenId = "revoke-me";
    const std::string token = expectOk(signer.issue(claims, 10min, kNow));
    ASSERT_TRUE(verifier.verify(token, kNow).has_value());

    list->revoke("revoke-me", kNow + 10min);
    EXPECT_EQ(verifier.verify(token, kNow).error().code, jwtns::TokenErrorCode::Revoked);

    EXPECT_EQ(list->purgeExpired(kNow + 5min), 0u);       // still needed
    EXPECT_EQ(list->purgeExpired(kNow + 11min), 1u);      // no longer needed: the token has expired
    EXPECT_EQ(list->size(), 0u);
}

TEST_F(TokenSuite, RevocationSurvivesARestartOnlyWhenReplayed) {
    // RevocationList lives in memory. A caller that needs revocations across restarts keeps its own record
    // (one line per revoked token: jti and expiry in epoch seconds) and replays it into the new list.
    const auto recordPath = std::filesystem::temp_directory_path() /
                            ("tk4cpp-jwt-revocations-" + std::to_string(::getpid()) + ".txt");
    auto signer = makeSigner();

    auto claims = sampleClaims();
    claims.tokenId = "restart-1";
    const std::string token = expectOk(signer.issue(claims, 10min, kNow));
    const auto expiry = kNow + 10min;

    {   // Before the restart: the token is revoked, and the caller records it.
        auto verifier = makeVerifier();
        auto list = std::make_shared<jwtns::RevocationList>();
        verifier.setRevocationList(list);
        list->revoke("restart-1", expiry);
        EXPECT_EQ(verifier.verify(token, kNow).error().code, jwtns::TokenErrorCode::Revoked);

        std::ofstream record(recordPath, std::ios::trunc);
        record << "restart-1 " << std::chrono::duration_cast<std::chrono::seconds>(expiry.time_since_epoch()).count()
               << "\n";
    }

    {   // After the restart without replay: the list is empty, so the revoked token is accepted again.
        auto verifier = makeVerifier();
        verifier.setRevocationList(std::make_shared<jwtns::RevocationList>());
        EXPECT_TRUE(verifier.verify(token, kNow).has_value());
    }

    {   // After the restart with replay: the recorded revocation is restored and the token is refused.
        auto verifier = makeVerifier();
        auto list = std::make_shared<jwtns::RevocationList>();
        verifier.setRevocationList(list);
        std::ifstream record(recordPath);
        std::string jti;
        long long expirySeconds = 0;
        ASSERT_TRUE(static_cast<bool>(record >> jti >> expirySeconds));
        list->revoke(jti, jwtns::TimePoint(std::chrono::seconds(expirySeconds)));
        EXPECT_EQ(verifier.verify(token, kNow).error().code, jwtns::TokenErrorCode::Revoked);
    }

    std::error_code ignored;
    std::filesystem::remove(recordPath, ignored);
}

TEST_F(TokenSuite, RevocationOnlyAffectsTheListedToken) {
    jwtns::RevocationList list;
    list.revoke("a", kNow + 1h);
    EXPECT_TRUE(list.isRevoked("a", kNow));
    EXPECT_FALSE(list.isRevoked("b", kNow));
    EXPECT_FALSE(list.isRevoked("a", kNow + 2h));
}

// ---- Key removal -----------------------------------------------------------------------------------

TEST_F(TokenSuite, RemovedKeyRefusesItsTokensAndOnlyThem) {
    auto signer = makeSigner();     // ed-1 is active
    auto verifier = makeVerifier();
    const std::string byEd = expectOk(signer.issue(sampleClaims(), 5min, kNow));
    ASSERT_TRUE(signer.setActiveKey("ec-1").has_value());
    const std::string byEc = expectOk(signer.issue(sampleClaims(), 5min, kNow));
    ASSERT_TRUE(verifier.verify(byEd, kNow).has_value());
    ASSERT_TRUE(verifier.verify(byEc, kNow).has_value());

    EXPECT_TRUE(verifier.removeKey("ed-1"));
    EXPECT_FALSE(verifier.removeKey("ed-1"));       // already gone
    EXPECT_FALSE(verifier.removeKey("missing"));    // never registered

    auto refused = verifier.verify(byEd, kNow);
    ASSERT_FALSE(refused.has_value());
    EXPECT_EQ(refused.error().code, jwtns::TokenErrorCode::UnknownKeyId);
    EXPECT_TRUE(verifier.verify(byEc, kNow).has_value());
}

TEST_F(TokenSuite, RemovedKeyCanBeRegisteredAgainOnlyExplicitly) {
    auto signer = makeSigner();
    auto verifier = makeVerifier();
    const std::string token = expectOk(signer.issue(sampleClaims(), 5min, kNow));
    ASSERT_TRUE(verifier.removeKey("ed-1"));
    ASSERT_FALSE(verifier.verify(token, kNow).has_value());

    auto edPub = expectOk(ed->publicKey());
    EXPECT_TRUE(verifier.addKey("ed-1", edPub, jwtns::Algorithm::EdDSA).has_value());
    EXPECT_TRUE(verifier.verify(token, kNow).has_value());
}

TEST_F(TokenSuite, RemoveKeyIsSafeWhileOtherThreadsVerify) {
    // Readers must only ever see success or UnknownKeyId; any other error means a torn read of keys_.
    auto signer = makeSigner();     // ed-1 active
    auto verifier = makeVerifier();
    const std::string token = expectOk(signer.issue(sampleClaims(), 5min, kNow));
    auto edPub = expectOk(ed->publicKey());

    std::atomic<int> unexpected{0};
    std::atomic<bool> stop{false};
    std::vector<std::thread> readers;
    for (int t = 0; t < 4; ++t) {
        readers.emplace_back([&] {
            while (!stop.load()) {
                auto r = verifier.verify(token, kNow);
                if (!r.has_value() && r.error().code != jwtns::TokenErrorCode::UnknownKeyId) ++unexpected;
            }
        });
    }
    for (int i = 0; i < 300; ++i) {
        EXPECT_TRUE(verifier.removeKey("ed-1"));      // EXPECT, not ASSERT: readers must be joined
        EXPECT_TRUE(verifier.addKey("ed-1", edPub, jwtns::Algorithm::EdDSA).has_value());
    }
    stop = true;
    for (auto& th : readers) th.join();
    EXPECT_EQ(unexpected.load(), 0);
}

