#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <expected>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "jwt-cpp/jwt.h"
#include "TK4CPP/JWT/JWTHandler.h"

using TK4CPP::JWT::JWTHandler;
using TK4CPP::JWT::KeyError;

namespace
{
	/// Test key of exactly the minimum length. It is test data only, never a production secret.
	const std::string kKey(JWTHandler::minSecretKeyBytes, 'k');

	/// A second key, used to check that tokens signed with another key are rejected.
	const std::string kOtherKey(JWTHandler::minSecretKeyBytes, 'z');

	/// A third key, used for rotation tests.
	const std::string kThirdKey(JWTHandler::minSecretKeyBytes, 'q');

	/// Decodes a hexadecimal string into bytes (test helper for the RFC 5869 vector).
	std::string fromHex(const std::string& hex)
	{
		std::string out;
		for (std::size_t i = 0; i + 1 < hex.size(); i += 2)
			out.push_back(static_cast<char>(std::stoi(hex.substr(i, 2), nullptr, 16)));
		return out;
	}

	/// Encodes bytes as lowercase hexadecimal (test helper).
	std::string toHex(const std::string& bytes)
	{
		static const char digits[] = "0123456789abcdef";
		std::string out;
		for (const unsigned char c : bytes)
		{
			out.push_back(digits[c >> 4]);
			out.push_back(digits[c & 0x0f]);
		}
		return out;
	}
}

/**
 * @brief Fixture that sets a known key before each test and clears the keyring afterwards.
 * @details The keyring is process-wide state, so each test starts from a known state.
 */
class JWTHandlerKey : public ::testing::Test
{
protected:
	void SetUp() override
	{
		JWTHandler::clearSecretKey();
		ASSERT_TRUE(JWTHandler::setSecretKey(kKey).has_value());
	}

	void TearDown() override
	{
		JWTHandler::clearSecretKey();
	}
};

TEST_F(JWTHandlerKey, CreatedTokensValidateAndCarryTheUser)
{
	const auto token = JWTHandler::create("alice", {"admin", "dev"});
	EXPECT_TRUE(JWTHandler::validate(token));
	EXPECT_EQ(JWTHandler::getUser(token), "alice");
}

TEST_F(JWTHandlerKey, ChecksTheIssuer)
{
	const auto token = JWTHandler::create("alice", {});
	EXPECT_TRUE(JWTHandler::validate(token, "auth0"));
	EXPECT_FALSE(JWTHandler::validate(token, "somebody-else"));
}

TEST_F(JWTHandlerKey, ChecksClaims)
{
	const auto token = JWTHandler::create("alice", {});
	EXPECT_TRUE(JWTHandler::validate(token, {{"user", "alice"}}));
	EXPECT_FALSE(JWTHandler::validate(token, {{"user", "mallory"}}));
}

TEST_F(JWTHandlerKey, RejectsTamperedAndMalformedTokens)
{
	auto token = JWTHandler::create("alice", {});
	// Corrupt a character in the middle of the signature. (The last base64url character of a 32-byte HMAC
	// carries two padding bits that decoders ignore, so changing only that character may not change the signature.)
	char& c = token[token.size() - 10];
	c = (c == 'A') ? 'B' : 'A';
	EXPECT_FALSE(JWTHandler::validate(token));
	EXPECT_FALSE(JWTHandler::validate("not-a-token"));
	EXPECT_FALSE(JWTHandler::validate(""));
	EXPECT_TRUE(JWTHandler::getUser("not-a-token").empty());
}

TEST_F(JWTHandlerKey, RejectsExpiredTokens)
{
	const auto token = JWTHandler::create("alice", {}, std::chrono::seconds(-60));
	EXPECT_FALSE(JWTHandler::validate(token));
}

TEST_F(JWTHandlerKey, TokenSignedWithAnotherKeyIsRejected)
{
	const auto token = JWTHandler::create("alice", {});
	ASSERT_TRUE(JWTHandler::setSecretKey(kOtherKey).has_value());
	EXPECT_FALSE(JWTHandler::validate(token));
	EXPECT_TRUE(JWTHandler::getUser(token).empty());
}

TEST_F(JWTHandlerKey, SetSecretKeyReplacesTheWholeKeyring)
{
	ASSERT_TRUE(JWTHandler::addSigningKey("k1", kOtherKey).has_value());
	const auto tokenK1 = JWTHandler::create("alice", {});
	ASSERT_TRUE(JWTHandler::setSecretKey(kThirdKey).has_value());
	EXPECT_FALSE(JWTHandler::validate(tokenK1));
}

TEST_F(JWTHandlerKey, RejectsEmptyKey)
{
	const auto result = JWTHandler::setSecretKey("");
	ASSERT_FALSE(result.has_value());
	EXPECT_EQ(result.error(), KeyError::Empty);
}

TEST_F(JWTHandlerKey, RejectsShortKeyAndKeepsThePreviousOne)
{
	const auto token = JWTHandler::create("alice", {});
	const auto result = JWTHandler::setSecretKey(std::string(JWTHandler::minSecretKeyBytes - 1, 'x'));
	ASSERT_FALSE(result.has_value());
	EXPECT_EQ(result.error(), KeyError::TooShort);
	// The rejected key must not replace the working one.
	EXPECT_TRUE(JWTHandler::validate(token));
}

TEST_F(JWTHandlerKey, HasSecretKeyReflectsTheState)
{
	EXPECT_TRUE(JWTHandler::hasSecretKey());
	JWTHandler::clearSecretKey();
	EXPECT_FALSE(JWTHandler::hasSecretKey());
}

TEST_F(JWTHandlerKey, CreateThrowsWithoutKey)
{
	JWTHandler::clearSecretKey();
	EXPECT_THROW(JWTHandler::create("alice", {}), std::logic_error);
}

TEST_F(JWTHandlerKey, ValidateRejectsEverythingWithoutKey)
{
	const auto token = JWTHandler::create("alice", {});
	JWTHandler::clearSecretKey();
	EXPECT_FALSE(JWTHandler::validate(token));
	EXPECT_FALSE(JWTHandler::validate(token, "auth0"));
	EXPECT_TRUE(JWTHandler::getUser(token).empty());
}

TEST_F(JWTHandlerKey, RejectsTokenWithNoneAlgorithm)
{
	const auto unsecured = jwt::create().set_issuer("auth0").set_payload_claim("user", jwt::claim(std::string("mallory")))
		.sign(jwt::algorithm::none{});
	EXPECT_FALSE(JWTHandler::validate(unsecured));
}

// ----------------------------------------------------------------------------
//  Key ids and rotation
// ----------------------------------------------------------------------------

TEST_F(JWTHandlerKey, NewKeyIsWrittenAsKidAndOldKeyStillValidates)
{
	ASSERT_TRUE(JWTHandler::addSigningKey("k1", kOtherKey).has_value());
	const auto tokenK1 = JWTHandler::create("alice", {});
	EXPECT_EQ(jwt::decode(tokenK1).get_key_id(), "k1");

	ASSERT_TRUE(JWTHandler::addSigningKey("k2", kThirdKey).has_value());
	const auto tokenK2 = JWTHandler::create("alice", {});
	EXPECT_EQ(jwt::decode(tokenK2).get_key_id(), "k2");

	// Both keys are in the keyring, so both tokens validate during the rotation window.
	EXPECT_TRUE(JWTHandler::validate(tokenK1));
	EXPECT_TRUE(JWTHandler::validate(tokenK2));
}

TEST_F(JWTHandlerKey, RemovingAKeyInvalidatesItsTokens)
{
	ASSERT_TRUE(JWTHandler::addSigningKey("k1", kOtherKey).has_value());
	const auto tokenK1 = JWTHandler::create("alice", {});
	ASSERT_TRUE(JWTHandler::addSigningKey("k2", kThirdKey).has_value());
	const auto tokenK2 = JWTHandler::create("alice", {});

	EXPECT_TRUE(JWTHandler::removeSigningKey("k1"));
	EXPECT_FALSE(JWTHandler::validate(tokenK1));
	EXPECT_TRUE(JWTHandler::validate(tokenK2));
}

TEST_F(JWTHandlerKey, RemovingTheSigningKeyStopsSigning)
{
	ASSERT_TRUE(JWTHandler::addSigningKey("k1", kOtherKey).has_value());
	EXPECT_TRUE(JWTHandler::removeSigningKey("k1"));
	EXPECT_FALSE(JWTHandler::hasSecretKey());
	EXPECT_THROW(JWTHandler::create("alice", {}), std::logic_error);
}

TEST_F(JWTHandlerKey, RemoveUnknownKidReturnsFalse)
{
	EXPECT_FALSE(JWTHandler::removeSigningKey("no-such-kid"));
}

TEST_F(JWTHandlerKey, UnknownKidIsRejected)
{
	ASSERT_TRUE(JWTHandler::addSigningKey("k1", kOtherKey).has_value());
	const auto tokenK1 = JWTHandler::create("alice", {});
	// Only the legacy key (empty id) is in the keyring after this removal.
	EXPECT_TRUE(JWTHandler::removeSigningKey("k1"));
	ASSERT_TRUE(JWTHandler::setSecretKey(kKey).has_value());
	EXPECT_FALSE(JWTHandler::validate(tokenK1));
}

TEST_F(JWTHandlerKey, LegacyTokenWithoutKidValidatesAfterRotationUntilRemoved)
{
	const auto legacy = JWTHandler::create("alice", {});
	EXPECT_FALSE(jwt::decode(legacy).has_key_id());

	ASSERT_TRUE(JWTHandler::addSigningKey("k1", kOtherKey).has_value());
	EXPECT_TRUE(JWTHandler::validate(legacy));

	EXPECT_TRUE(JWTHandler::removeSigningKey(""));
	EXPECT_FALSE(JWTHandler::validate(legacy));
}

TEST_F(JWTHandlerKey, RejectsInvalidKeyIds)
{
	const auto empty = JWTHandler::addSigningKey("", kOtherKey);
	ASSERT_FALSE(empty.has_value());
	EXPECT_EQ(empty.error(), KeyError::InvalidKeyId);

	const auto tooLong = JWTHandler::addSigningKey(std::string(257, 'a'), kOtherKey);
	ASSERT_FALSE(tooLong.has_value());
	EXPECT_EQ(tooLong.error(), KeyError::InvalidKeyId);
}

TEST_F(JWTHandlerKey, RejectedKeyIdKeepsTheKeyring)
{
	const auto token = JWTHandler::create("alice", {});
	EXPECT_FALSE(JWTHandler::addSigningKey("", kOtherKey).has_value());
	EXPECT_TRUE(JWTHandler::validate(token));
}

// ----------------------------------------------------------------------------
//  Interoperability with jwt-cpp's own HS256 implementation
// ----------------------------------------------------------------------------

TEST_F(JWTHandlerKey, TokenFromJwtCppValidatesHere)
{
	const auto token = jwt::create()
		.set_issuer("auth0")
		.set_payload_claim("user", jwt::claim(std::string("bob")))
		.set_expires_at(std::chrono::system_clock::now() + std::chrono::minutes(5))
		.sign(jwt::algorithm::hs256{ kKey });
	EXPECT_TRUE(JWTHandler::validate(token));
	EXPECT_EQ(JWTHandler::getUser(token), "bob");
}

TEST_F(JWTHandlerKey, TokenFromHereValidatesInJwtCpp)
{
	const auto token = JWTHandler::create("carol", {"dev"});
	EXPECT_NO_THROW(jwt::verify()
		.with_issuer("auth0")
		.allow_algorithm(jwt::algorithm::hs256{ kKey })
		.verify(jwt::decode(token)));
}

// ----------------------------------------------------------------------------
//  Key generation and derivation (OpenSSL CSPRNG and HKDF)
// ----------------------------------------------------------------------------

TEST(JWTHandlerGeneration, GeneratesKeysOfTheRequestedLength)
{
	const auto defaultKey = JWTHandler::generateSecretKey();
	ASSERT_TRUE(defaultKey.has_value());
	EXPECT_EQ(defaultKey->size(), JWTHandler::minSecretKeyBytes);

	const auto longKey = JWTHandler::generateSecretKey(64);
	ASSERT_TRUE(longKey.has_value());
	EXPECT_EQ(longKey->size(), 64u);
}

TEST(JWTHandlerGeneration, RejectsTooShortRequests)
{
	const auto result = JWTHandler::generateSecretKey(JWTHandler::minSecretKeyBytes - 1);
	ASSERT_FALSE(result.has_value());
	EXPECT_EQ(result.error(), KeyError::TooShort);
}

TEST(JWTHandlerGeneration, TwoGeneratedKeysDiffer)
{
	const auto a = JWTHandler::generateSecretKey();
	const auto b = JWTHandler::generateSecretKey();
	ASSERT_TRUE(a.has_value() && b.has_value());
	EXPECT_NE(*a, *b);
}

TEST(JWTHandlerGeneration, GeneratedKeyWorksAsSigningKey)
{
	const auto key = JWTHandler::generateSecretKey();
	ASSERT_TRUE(key.has_value());
	ASSERT_TRUE(JWTHandler::setSecretKey(*key).has_value());
	const auto token = JWTHandler::create("dave", {});
	EXPECT_TRUE(JWTHandler::validate(token));
	JWTHandler::clearSecretKey();
}

TEST(JWTHandlerDerivation, MatchesRfc5869TestCase1)
{
	// RFC 5869, Appendix A.1 (HKDF-SHA256, basic test case).
	const std::string ikm = fromHex("0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b");
	const std::string salt = fromHex("000102030405060708090a0b0c");
	const std::string info = fromHex("f0f1f2f3f4f5f6f7f8f9");
	const auto okm = JWTHandler::deriveSecretKey(ikm, salt, info, 42);
	ASSERT_TRUE(okm.has_value());
	EXPECT_EQ(toHex(*okm),
		"3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865");
}

TEST(JWTHandlerDerivation, DifferentInfoGivesDifferentKeys)
{
	const auto a = JWTHandler::deriveSecretKey("master-secret", "", "purpose-a", 32);
	const auto b = JWTHandler::deriveSecretKey("master-secret", "", "purpose-b", 32);
	ASSERT_TRUE(a.has_value() && b.has_value());
	EXPECT_NE(*a, *b);
}

TEST(JWTHandlerDerivation, RejectsInvalidInputs)
{
	const auto empty = JWTHandler::deriveSecretKey("", "", "info", 32);
	ASSERT_FALSE(empty.has_value());
	EXPECT_EQ(empty.error(), KeyError::Empty);

	const auto zero = JWTHandler::deriveSecretKey("master", "", "info", 0);
	ASSERT_FALSE(zero.has_value());
	EXPECT_EQ(zero.error(), KeyError::InvalidLength);

	const auto tooLong = JWTHandler::deriveSecretKey("master", "", "info", 255 * 32 + 1);
	ASSERT_FALSE(tooLong.has_value());
	EXPECT_EQ(tooLong.error(), KeyError::InvalidLength);
}
