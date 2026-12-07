#include <gtest/gtest.h>

#include <chrono>
#include <expected>
#include <stdexcept>
#include <string>
#include <vector>

#include "TK4CPP/JWT/JWTHandler.h"

using TK4CPP::JWT::JWTHandler;
using TK4CPP::JWT::KeyError;

namespace
{
	/// Test key of exactly the minimum length. It is test data only, never a production secret.
	const std::string kKey(JWTHandler::minSecretKeyBytes, 'k');

	/// A second key, used to check that tokens signed with another key are rejected.
	const std::string kOtherKey(JWTHandler::minSecretKeyBytes, 'z');
}

/**
 * @brief Fixture that sets a known key before each test and clears it afterwards.
 * @details The key is process-wide state, so each test starts from a known state.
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

TEST_F(JWTHandlerKey, RotationInvalidatesOldTokensAndNewOnesWork)
{
	const auto oldToken = JWTHandler::create("alice", {});
	ASSERT_TRUE(JWTHandler::setSecretKey(kOtherKey).has_value());
	const auto newToken = JWTHandler::create("alice", {});
	EXPECT_FALSE(JWTHandler::validate(oldToken));
	EXPECT_TRUE(JWTHandler::validate(newToken));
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
