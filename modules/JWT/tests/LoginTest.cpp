/**
 * @file LoginTest.cpp
 * @brief GoogleTest suite for the operator directory and the login service (OperatorDirectory, OperatorLogin).
 *
 * @details
 * Password hashes use a low iteration count (the hashing minimum, 100 000) so the suite stays quick. The decoy hash
 * uses the same count. A test that checks the default count of 600 000 is in the upgrade test below.
 *
 * @see include/TK4CPP/JWT/Login.h
 */
#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <expected>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "TK4CPP/Crypto/Crypto.h"
#include "TK4CPP/JWT/Login.h"

namespace jwtns = TK4CPP::JWT;
namespace crypto = TK4CPP::Crypto;
using namespace std::chrono_literals;

namespace {

constexpr std::uint32_t kFastIterations = 100000;
const jwtns::TimePoint kNow = jwtns::TimePoint{} + std::chrono::seconds{1800000000};

template <class T, class E>
T expectOk(std::expected<T, E> result) {
    if (!result) {
        throw std::runtime_error("unexpected error: " + result.error().message);
    }
    return std::move(*result);
}

/// Adds an operator with a fast hash, so tests do not pay for the default iteration count.
void addFast(jwtns::OperatorDirectory& dir, std::string username, std::string_view password,
             std::vector<std::string> roles) {
    auto hash = crypto::hashPassword(password, crypto::PasswordHashParams{kFastIterations});
    ASSERT_TRUE(hash.has_value());
    ASSERT_TRUE(dir.addOperatorWithHash(std::move(username), std::move(*hash), std::move(roles)).has_value());
}

/// Signer with one Ed25519 key, plus the public key a verifier needs.
struct Keys {
    jwtns::Signer signer;
    jwtns::Verifier verifier;
};

Keys makeKeys() {
    auto key = expectOk(crypto::generatePrivateKey(crypto::KeyType::Ed25519));
    auto signer = expectOk(jwtns::Signer::create("peacock-dispatcher"));
    EXPECT_TRUE(signer.addKey("ops-1", key, jwtns::Algorithm::EdDSA).has_value());
    auto verifier = expectOk(jwtns::Verifier::create({"peacock-dispatcher", "peacock-agent", 30s}));
    auto pub = expectOk(key.publicKey());
    EXPECT_TRUE(verifier.addKey("ops-1", pub, jwtns::Algorithm::EdDSA).has_value());
    return {std::move(signer), std::move(verifier)};
}

jwtns::LoginPolicy defaultPolicy() {
    jwtns::LoginPolicy policy;
    policy.audience = "peacock-agent";
    policy.tokenLifetime = 15min;
    policy.maxFailures = 3;
    policy.lockout = 10min;
    policy.decoyIterations = kFastIterations;
    return policy;
}

std::shared_ptr<jwtns::OperatorLogin> makeLogin(std::shared_ptr<jwtns::OperatorDirectory> dir, jwtns::Signer signer,
                                                jwtns::LoginPolicy policy) {
    return expectOk(jwtns::OperatorLogin::create(std::move(dir), std::move(signer), std::move(policy)));
}

} // namespace

// ---- Directory --------------------------------------------------------------------------------

TEST(OperatorDirectory, AddFindRemove) {
    jwtns::OperatorDirectory dir;
    addFast(dir, "mario.rossi", "pw", {"operator"});
    EXPECT_EQ(dir.size(), 1u);
    const auto found = dir.find("mario.rossi");
    ASSERT_TRUE(found.has_value());
    EXPECT_EQ(found->roles, (std::vector<std::string>{"operator"}));
    EXPECT_FALSE(dir.find("nobody").has_value());
    EXPECT_TRUE(dir.removeOperator("mario.rossi"));
    EXPECT_FALSE(dir.removeOperator("mario.rossi"));
}

TEST(OperatorDirectory, DuplicateAndInvalidNamesAreRejected) {
    jwtns::OperatorDirectory dir;
    addFast(dir, "anna", "pw", {});
    auto dup = dir.addOperator("anna", "other", {});
    ASSERT_FALSE(dup.has_value());
    EXPECT_EQ(dup.error().code, jwtns::TokenErrorCode::InvalidConfiguration);

    EXPECT_FALSE(dir.addOperator("has space", "pw", {}).has_value());
    EXPECT_FALSE(dir.addOperator("tab\tname", "pw", {}).has_value());
    EXPECT_FALSE(dir.addOperator("", "pw", {}).has_value());
    EXPECT_FALSE(dir.addOperator("ok-user", "pw", {"bad role,comma"}).has_value());
}

TEST(OperatorDirectory, SerializeAndParseRoundTrip) {
    jwtns::OperatorDirectory dir;
    addFast(dir, "anna", "pw1", {"admin", "operator"});
    addFast(dir, "luca", "pw2", {});
    const std::string text = dir.serialize();

    auto parsed = expectOk(jwtns::OperatorDirectory::parse(text));
    EXPECT_EQ(parsed->size(), 2u);
    EXPECT_EQ(parsed->find("anna")->roles, (std::vector<std::string>{"admin", "operator"}));
    EXPECT_TRUE(parsed->find("luca")->roles.empty());
    EXPECT_EQ(parsed->find("anna")->encodedHash, dir.find("anna")->encodedHash);
}

TEST(OperatorDirectory, ParseIgnoresCommentsAndBlankLinesAndRejectsBadLines) {
    auto ok = jwtns::OperatorDirectory::parse("# operators\n\n");
    ASSERT_TRUE(ok.has_value());
    EXPECT_EQ((*ok)->size(), 0u);

    const auto bad = jwtns::OperatorDirectory::parse("anna\tonly-two-fields\n");
    ASSERT_FALSE(bad.has_value());
    EXPECT_EQ(bad.error().code, jwtns::TokenErrorCode::InvalidConfiguration);

    const auto badHash = jwtns::OperatorDirectory::parse("anna\tnot-a-phc-string\t\n");
    EXPECT_FALSE(badHash.has_value());
}

TEST(OperatorDirectory, ReplaceHashKeepsRoles) {
    jwtns::OperatorDirectory dir;
    addFast(dir, "anna", "old", {"admin"});
    auto fresh = expectOk(crypto::hashPassword("new", crypto::PasswordHashParams{kFastIterations + 1}));
    ASSERT_TRUE(dir.replaceHash("anna", fresh).has_value());
    EXPECT_EQ(dir.find("anna")->encodedHash, fresh);
    EXPECT_EQ(dir.find("anna")->roles, (std::vector<std::string>{"admin"}));
    EXPECT_FALSE(dir.replaceHash("nobody", fresh).has_value());
}

// ---- Login ------------------------------------------------------------------------------------

TEST(OperatorLogin, CorrectPasswordIssuesVerifiableToken) {
    auto keys = makeKeys();
    auto dir = std::make_shared<jwtns::OperatorDirectory>();
    addFast(*dir, "anna", "correct horse", {"admin"});
    auto login = makeLogin(dir, keys.signer, defaultPolicy());

    const std::string token = expectOk(login->login("anna", "correct horse", kNow));
    const auto claims = expectOk(keys.verifier.verify(token, kNow));
    EXPECT_EQ(claims.subject, "anna");
    EXPECT_EQ(claims.roles, (std::vector<std::string>{"admin"}));
    EXPECT_EQ(claims.audience, (std::vector<std::string>{"peacock-agent"}));
    EXPECT_EQ(claims.expiresAt, kNow + 15min);
}

TEST(OperatorLogin, WrongPasswordAndUnknownUserGiveTheSameError) {
    auto keys = makeKeys();
    auto dir = std::make_shared<jwtns::OperatorDirectory>();
    addFast(*dir, "anna", "correct horse", {});
    auto login = makeLogin(dir, keys.signer, defaultPolicy());

    const auto wrongPassword = login->login("anna", "wrong", kNow);
    const auto unknownUser = login->login("nobody", "correct horse", kNow);
    ASSERT_FALSE(wrongPassword.has_value());
    ASSERT_FALSE(unknownUser.has_value());
    EXPECT_EQ(wrongPassword.error().code, jwtns::TokenErrorCode::InvalidCredentials);
    EXPECT_EQ(unknownUser.error().code, jwtns::TokenErrorCode::InvalidCredentials);
    EXPECT_EQ(wrongPassword.error().message, unknownUser.error().message);
}

TEST(OperatorLogin, EmptyAndOversizedPasswordsAreRefused) {
    auto keys = makeKeys();
    auto dir = std::make_shared<jwtns::OperatorDirectory>();
    addFast(*dir, "anna", "pw", {});
    auto login = makeLogin(dir, keys.signer, defaultPolicy());
    EXPECT_EQ(login->login("anna", "", kNow).error().code, jwtns::TokenErrorCode::InvalidCredentials);
    const std::string huge(crypto::kMaxPasswordBytes + 1, 'x');
    EXPECT_EQ(login->login("anna", huge, kNow).error().code, jwtns::TokenErrorCode::InvalidCredentials);
}

TEST(OperatorLogin, LockoutAfterMaxFailuresEvenForUnknownNames) {
    auto keys = makeKeys();
    auto dir = std::make_shared<jwtns::OperatorDirectory>();
    addFast(*dir, "anna", "pw", {});
    auto login = makeLogin(dir, keys.signer, defaultPolicy());  // maxFailures = 3

    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(login->login("anna", "wrong", kNow).error().code, jwtns::TokenErrorCode::InvalidCredentials);
    }
    // Locked: even the right password is refused until the lockout ends.
    EXPECT_EQ(login->login("anna", "pw", kNow + 1min).error().code, jwtns::TokenErrorCode::AccountLocked);

    // The same applies to a username that does not exist, so the lock does not reveal which accounts exist.
    for (int i = 0; i < 3; ++i) {
        EXPECT_FALSE(login->login("ghost", "x", kNow).has_value());
    }
    EXPECT_EQ(login->login("ghost", "x", kNow).error().code, jwtns::TokenErrorCode::AccountLocked);

    // After the lockout the account works again, with the failure count reset.
    EXPECT_TRUE(login->login("anna", "pw", kNow + 10min + 1s).has_value());
}

TEST(OperatorLogin, SuccessClearsTheFailureCount) {
    auto keys = makeKeys();
    auto dir = std::make_shared<jwtns::OperatorDirectory>();
    addFast(*dir, "anna", "pw", {});
    auto login = makeLogin(dir, keys.signer, defaultPolicy());  // maxFailures = 3

    EXPECT_FALSE(login->login("anna", "wrong", kNow).has_value());
    EXPECT_FALSE(login->login("anna", "wrong", kNow).has_value());
    EXPECT_TRUE(login->login("anna", "pw", kNow).has_value());  // clears the count
    EXPECT_FALSE(login->login("anna", "wrong", kNow).has_value());
    EXPECT_FALSE(login->login("anna", "wrong", kNow).has_value());
    // Two failures after the success are still below the limit of 3.
    EXPECT_TRUE(login->login("anna", "pw", kNow).has_value());
}

TEST(OperatorLogin, OldHashIsUpgradedAtTheNextLogin) {
    auto keys = makeKeys();
    auto dir = std::make_shared<jwtns::OperatorDirectory>();
    addFast(*dir, "anna", "pw", {});  // stored with 100 000 iterations
    const std::string before = dir->find("anna")->encodedHash;
    EXPECT_TRUE(*crypto::passwordNeedsRehash(before, crypto::kDefaultPasswordIterations));

    auto login = makeLogin(dir, keys.signer, defaultPolicy());
    ASSERT_TRUE(login->login("anna", "pw", kNow).has_value());

    const std::string after = dir->find("anna")->encodedHash;
    EXPECT_NE(after, before);
    EXPECT_FALSE(*crypto::passwordNeedsRehash(after, crypto::kDefaultPasswordIterations));
    EXPECT_TRUE(*crypto::verifyPassword("pw", after));
}

TEST(OperatorLogin, DirectoryChangesAreSeenByTheNextLogin) {
    auto keys = makeKeys();
    auto dir = std::make_shared<jwtns::OperatorDirectory>();
    addFast(*dir, "anna", "pw", {});
    auto login = makeLogin(dir, keys.signer, defaultPolicy());
    ASSERT_TRUE(login->login("anna", "pw", kNow).has_value());

    dir->removeOperator("anna");
    EXPECT_EQ(login->login("anna", "pw", kNow).error().code, jwtns::TokenErrorCode::InvalidCredentials);
}

TEST(OperatorLogin, PolicyBoundsAreEnforced) {
    auto keys = makeKeys();
    auto dir = std::make_shared<jwtns::OperatorDirectory>();

    auto noAudience = defaultPolicy();
    noAudience.audience.clear();
    EXPECT_EQ(jwtns::OperatorLogin::create(dir, keys.signer, noAudience).error().code,
              jwtns::TokenErrorCode::InvalidConfiguration);

    auto noFailures = defaultPolicy();
    noFailures.maxFailures = 0;
    EXPECT_EQ(jwtns::OperatorLogin::create(dir, keys.signer, noFailures).error().code,
              jwtns::TokenErrorCode::InvalidConfiguration);

    auto tooLong = defaultPolicy();
    tooLong.tokenLifetime = jwtns::kMaxTokenLifetime + 1s;
    EXPECT_EQ(jwtns::OperatorLogin::create(dir, keys.signer, tooLong).error().code,
              jwtns::TokenErrorCode::InvalidConfiguration);

    EXPECT_EQ(jwtns::OperatorLogin::create(nullptr, keys.signer, defaultPolicy()).error().code,
              jwtns::TokenErrorCode::InvalidConfiguration);
}

TEST(OperatorLogin, ConcurrentLoginsForDifferentOperatorsAllSucceed) {
    auto keys = makeKeys();
    auto dir = std::make_shared<jwtns::OperatorDirectory>();
    for (int i = 0; i < 4; ++i) {
        addFast(*dir, "op" + std::to_string(i), "pw" + std::to_string(i), {"operator"});
    }
    auto login = makeLogin(dir, keys.signer, defaultPolicy());

    std::vector<std::thread> threads;
    std::vector<int> ok(4, 0);
    for (int i = 0; i < 4; ++i) {
        threads.emplace_back([&, i] {
            ok[i] = login->login("op" + std::to_string(i), "pw" + std::to_string(i), kNow).has_value() ? 1 : 0;
        });
    }
    for (auto& t : threads) {
        t.join();
    }
    EXPECT_EQ(ok, (std::vector<int>{1, 1, 1, 1}));
}
