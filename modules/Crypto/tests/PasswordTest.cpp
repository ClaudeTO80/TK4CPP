/**
 * @file PasswordTest.cpp
 * @brief GoogleTest suite for PBKDF2-HMAC-SHA256 password hashing in TK4CPP::Crypto.
 *
 * @details
 * The known-answer string was computed with Python's `hashlib.pbkdf2_hmac` (password "password",
 * salt "saltsalt", 4096 iterations, 32 output bytes), so a mismatch points at the module and not at
 * a mistyped constant.
 *
 * @see include/TK4CPP/Crypto/Password.h
 */
#include <gtest/gtest.h>

#include <string>
#include <string_view>

#include "TK4CPP/Crypto/Crypto.h"

namespace crypto = TK4CPP::Crypto;

namespace {

/// PHC string from Python: PBKDF2-HMAC-SHA256("password", "saltsalt", 4096, 32).
constexpr std::string_view kKnownAnswer = "$pbkdf2-sha256$i=4096$c2FsdHNhbHQ$ZiMD/VuDIBLM8rT9ZlFkcm8vO44PH2jtvpsH6s4pwvU";

/// Unwraps a Result: a failed Result fails the test with its code.
template <class T>
T expectOk(crypto::Result<T> result) {
    if (!result) {
        ADD_FAILURE() << "unexpected error " << crypto::toString(result.error().code) << ": "
                      << result.error().message;
        return T{};
    }
    return std::move(*result);
}

} // namespace

TEST(PasswordKnownAnswer, MatchesPythonReference) {
    EXPECT_TRUE(expectOk(crypto::verifyPassword("password", kKnownAnswer)));
    EXPECT_FALSE(expectOk(crypto::verifyPassword("Password", kKnownAnswer)));
}

TEST(PasswordHash, FormatIsPhcWithIterationsSaltAndHash) {
    const std::string hash = expectOk(crypto::hashPassword("correct horse"));
    EXPECT_EQ(hash.rfind("$pbkdf2-sha256$i=600000$", 0), 0u);
    // 16-byte salt -> 22 base64 characters; 32-byte hash -> 43 characters; no padding.
    const auto last = hash.rfind('$');
    EXPECT_EQ(hash.size() - (last + 1), 43u);
    // The iteration field contains '=', so check the salt and hash fields only.
    EXPECT_EQ(hash.substr(last + 1).find('='), std::string::npos);
}

TEST(PasswordHash, RoundTripAcceptsOnlyTheRightPassword) {
    crypto::PasswordHashParams params;
    params.iterations = 100000;
    const std::string hash = expectOk(crypto::hashPassword("s3cret! ünïcode\x01", params));
    EXPECT_TRUE(expectOk(crypto::verifyPassword("s3cret! ünïcode\x01", hash)));
    EXPECT_FALSE(expectOk(crypto::verifyPassword("s3cret! ünïcode", hash)));
    EXPECT_FALSE(expectOk(crypto::verifyPassword("S3cret! ünïcode\x01", hash)));
}

TEST(PasswordHash, SaltIsRandomPerHash) {
    const std::string a = expectOk(crypto::hashPassword("same"));
    const std::string b = expectOk(crypto::hashPassword("same"));
    EXPECT_NE(a, b);
}

TEST(PasswordHash, RehashNeededBelowTargetIterations) {
    crypto::PasswordHashParams params;
    params.iterations = 100000;
    const std::string old = expectOk(crypto::hashPassword("pw", params));
    EXPECT_TRUE(expectOk(crypto::passwordNeedsRehash(old, crypto::kDefaultPasswordIterations)));
    EXPECT_FALSE(expectOk(crypto::passwordNeedsRehash(old, 100000)));
}

TEST(PasswordInput, EmptyOrOversizedPasswordIsRejected) {
    EXPECT_EQ(crypto::hashPassword("").error().code, crypto::ErrorCode::InvalidLength);
    const std::string huge(crypto::kMaxPasswordBytes + 1, 'a');
    EXPECT_EQ(crypto::hashPassword(huge).error().code, crypto::ErrorCode::InvalidLength);
    EXPECT_EQ(crypto::verifyPassword("", kKnownAnswer).error().code, crypto::ErrorCode::InvalidLength);
}

TEST(PasswordInput, IterationBoundsAreEnforced) {
    crypto::PasswordHashParams low;
    low.iterations = crypto::kMinPasswordIterationsToHash - 1;
    EXPECT_EQ(crypto::hashPassword("pw", low).error().code, crypto::ErrorCode::InvalidLength);

    crypto::PasswordHashParams high;
    high.iterations = crypto::kMaxPasswordIterations + 1;
    EXPECT_EQ(crypto::hashPassword("pw", high).error().code, crypto::ErrorCode::InvalidLength);
}

TEST(PasswordFormat, MalformedStoredHashesAreInvalidFormat) {
    const std::string bad[] = {
        "",
        "$argon2id$v=19$m=65536,t=3,p=4$c2FsdHNhbHQ$ZiMD",
        "$pbkdf2-sha256$i=abc$c2FsdHNhbHQ$ZiMD/VuDIBLM8rT9ZlFkcm8vO44PH2jtvpsH6s4pwvU",
        "$pbkdf2-sha256$4096$c2FsdHNhbHQ$ZiMD/VuDIBLM8rT9ZlFkcm8vO44PH2jtvpsH6s4pwvU",
        "$pbkdf2-sha256$i=4096$c2FsdHNhbHQ",
        "$pbkdf2-sha256$i=4096$c2FsdHNhbHQ$ZiMD/VuDIBLM8rT9ZlFkcm8vO44PH2jtvpsH6s4pwvU$extra",
        "$pbkdf2-sha256$i=4096$c2Fs$ZiMD/VuDIBLM8rT9ZlFkcm8vO44PH2jtvpsH6s4pwvU",  // salt too short
        "$pbkdf2-sha256$i=4096$c2FsdHNhbHQ=$ZiMD/VuDIBLM8rT9ZlFkcm8vO44PH2jtvpsH6s4pwvU",  // padding
    };
    for (const std::string& text : bad) {
        const auto result = crypto::verifyPassword("password", text);
        ASSERT_FALSE(result.has_value()) << text;
        EXPECT_EQ(result.error().code, crypto::ErrorCode::InvalidFormat) << text;
    }
}

TEST(PasswordFormat, OversizedOrWeakStoredIterationsAreRejected) {
    const std::string tooMany = "$pbkdf2-sha256$i=10000001$c2FsdHNhbHQ$ZiMD/VuDIBLM8rT9ZlFkcm8vO44PH2jtvpsH6s4pwvU";
    EXPECT_EQ(crypto::verifyPassword("password", tooMany).error().code, crypto::ErrorCode::InvalidLength);

    const std::string tooFew = "$pbkdf2-sha256$i=999$c2FsdHNhbHQ$ZiMD/VuDIBLM8rT9ZlFkcm8vO44PH2jtvpsH6s4pwvU";
    EXPECT_EQ(crypto::verifyPassword("password", tooFew).error().code, crypto::ErrorCode::InvalidLength);
}
