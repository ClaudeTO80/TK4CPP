#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <expected>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <sstream>
#include <utility>

// The test binary links the module, so it must see jwt-cpp with the same traits as the module: a second set of
// default overloads (picojson) would clash with the nlohmann ones, which is an ODR violation.
#define JWT_DISABLE_PICOJSON
#include "jwt-cpp/jwt.h"
#include "jwt-cpp/traits/nlohmann-json/defaults.h"
#include "TK4CPP/JWT/JWTHandler.h"

#if defined(__linux__)
#include <sys/resource.h>
#endif

using TK4CPP::JWT::JWTHandler;
using TK4CPP::JWT::KeyError;
using TK4CPP::JWT::KeyMemoryPolicy;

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
 * @details The keyring and the memory policy are process-wide state, so each test starts from a known state.
 */
class JWTHandlerKey : public ::testing::Test
{
protected:
	void SetUp() override
	{
		JWTHandler::setKeyMemoryPolicy(KeyMemoryPolicy::BestEffort);
		JWTHandler::clearSecretKey();
		ASSERT_TRUE(JWTHandler::setSecretKey(kKey).has_value());
	}

	void TearDown() override
	{
		JWTHandler::clearSecretKey();
		JWTHandler::setKeyMemoryPolicy(KeyMemoryPolicy::BestEffort);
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
//  Claims: iat, jti and the configurable issuer
// ----------------------------------------------------------------------------

namespace
{
	/// Restores the default issuer when a test that changed it ends, also when an assertion fails.
	struct IssuerGuard
	{
		~IssuerGuard() { JWTHandler::setIssuer("auth0"); }
	};

	/// Returns the current time in whole seconds since the Unix epoch.
	std::chrono::seconds nowSeconds()
	{
		return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch());
	}
}

TEST_F(JWTHandlerKey, CreateWritesIssueTimeMatchingNotBefore)
{
	const auto before = nowSeconds();
	const auto token = JWTHandler::create("alice", {});
	const auto after = nowSeconds();

	const auto iat = JWTHandler::issuedAt(token);
	ASSERT_TRUE(iat.has_value());
	EXPECT_GE(iat->count(), before.count());
	EXPECT_LE(iat->count(), after.count());
	// iat and nbf are both written from the same issue time, in whole seconds.
	const auto notBefore = std::chrono::duration_cast<std::chrono::seconds>(
		jwt::decode(token).get_not_before().time_since_epoch());
	EXPECT_EQ(iat->count(), notBefore.count());
}

TEST_F(JWTHandlerKey, CreateWritesA128BitHexTokenId)
{
	const auto id = JWTHandler::tokenId(JWTHandler::create("alice", {}));
	ASSERT_TRUE(id.has_value());
	EXPECT_EQ(id->size(), 32u);
	for (const char c : *id)
		EXPECT_TRUE((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')) << "not lowercase hex: " << *id;
}

TEST_F(JWTHandlerKey, TokenIdentifiersDoNotRepeat)
{
	std::set<std::string> ids;
	for (int i = 0; i < 200; ++i)
	{
		const auto id = JWTHandler::tokenId(JWTHandler::create("alice", {}));
		ASSERT_TRUE(id.has_value());
		ids.insert(*id);
	}
	EXPECT_EQ(ids.size(), 200u);
}

TEST_F(JWTHandlerKey, ClaimAccessorsDoNotReturnValuesForMissingOrBrokenClaims)
{
	// Signed with the test key, so the signature is valid, but it has no iat and no jti.
	const auto bare = jwt::create().set_issuer("auth0").set_payload_claim("user", jwt::claim(std::string("alice")))
		.sign(jwt::algorithm::hs256{ kKey });
	EXPECT_FALSE(JWTHandler::issuedAt(bare).has_value());
	EXPECT_FALSE(JWTHandler::tokenId(bare).has_value());

	EXPECT_FALSE(JWTHandler::issuedAt("not-a-token").has_value());
	EXPECT_FALSE(JWTHandler::tokenId("not-a-token").has_value());

	// A non-numeric iat is not a time.
	const auto textIat = jwt::create().set_issuer("auth0").set_payload_claim("iat", jwt::claim(std::string("soon")))
		.sign(jwt::algorithm::hs256{ kKey });
	EXPECT_FALSE(JWTHandler::issuedAt(textIat).has_value());
}

TEST_F(JWTHandlerKey, IssuerDefaultsToAuth0AndIsWrittenToIss)
{
	IssuerGuard guard;
	EXPECT_EQ(JWTHandler::issuer(), "auth0");

	const auto token = JWTHandler::create("alice", {});
	EXPECT_EQ(jwt::decode(token).get_issuer(), "auth0");
	EXPECT_TRUE(JWTHandler::validate(token, "auth0"));
}

TEST_F(JWTHandlerKey, SetIssuerChangesIssAndTheIssuerCheck)
{
	IssuerGuard guard;
	ASSERT_TRUE(JWTHandler::setIssuer("rws-test"));
	EXPECT_EQ(JWTHandler::issuer(), "rws-test");

	const auto token = JWTHandler::create("alice", {});
	EXPECT_EQ(jwt::decode(token).get_issuer(), "rws-test");
	EXPECT_TRUE(JWTHandler::validate(token, "rws-test"));
	EXPECT_FALSE(JWTHandler::validate(token, "auth0"));
}

TEST_F(JWTHandlerKey, SetIssuerRejectsEmptyAndTooLongValuesAndKeepsThePrevious)
{
	IssuerGuard guard;
	ASSERT_TRUE(JWTHandler::setIssuer("kept"));
	EXPECT_FALSE(JWTHandler::setIssuer(""));
	EXPECT_FALSE(JWTHandler::setIssuer(std::string(257, 'x')));
	EXPECT_EQ(JWTHandler::issuer(), "kept");

	EXPECT_TRUE(JWTHandler::setIssuer(std::string(256, 'x')));
	EXPECT_EQ(JWTHandler::issuer().size(), 256u);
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
	// The cast makes a prvalue: binding minSecretKeyBytes to a reference would odr-use it, and on Windows
	// the DLL does not export the storage of this static constexpr member (MinGW link error).
	EXPECT_EQ(defaultKey->size(), std::size_t{ JWTHandler::minSecretKeyBytes });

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

// ----------------------------------------------------------------------------
//  Span overloads (no std::string copy of the key in the caller)
// ----------------------------------------------------------------------------

namespace
{
	/// Fixed 32-byte test key in read-only data. It is never copied to the heap by the test itself,
	/// so the residue test below can search writable memory for it without matching the test's own copies.
	constexpr unsigned char kResidueKey[32] = {
		0xA7, 0x13, 0x5C, 0xE9, 0x42, 0xB8, 0x1D, 0x6F, 0x90, 0x3E, 0xC4, 0x27, 0x8B, 0x5A, 0xF1, 0x0D,
		0x6E, 0xA2, 0x39, 0xC7, 0x14, 0xD8, 0x5B, 0x0F, 0x72, 0xE6, 0x9C, 0x48, 0xB3, 0x21, 0xFE, 0x67
	};

	/// A span over the read-only test key.
	std::span<const std::byte> residueKeySpan() noexcept
	{
		return { reinterpret_cast<const std::byte*>(kResidueKey), sizeof kResidueKey };
	}
}

TEST(JWTHandlerSpan, SpanOverloadSetsAWorkingKey)
{
	JWTHandler::clearSecretKey();
	ASSERT_TRUE(JWTHandler::setSecretKey(residueKeySpan()).has_value());
	const auto token = JWTHandler::create("alice", {});
	EXPECT_TRUE(JWTHandler::validate(token));
	JWTHandler::clearSecretKey();
}

TEST(JWTHandlerSpan, SpanOverloadRejectsEmptyAndShortKeys)
{
	const auto empty = JWTHandler::setSecretKey(std::span<const std::byte>{});
	ASSERT_FALSE(empty.has_value());
	EXPECT_EQ(empty.error(), KeyError::Empty);

	const auto shortSpan = JWTHandler::setSecretKey(residueKeySpan().first(JWTHandler::minSecretKeyBytes - 1));
	ASSERT_FALSE(shortSpan.has_value());
	EXPECT_EQ(shortSpan.error(), KeyError::TooShort);
}

TEST(JWTHandlerSpan, AddSigningKeyWithSpanWritesKid)
{
	JWTHandler::clearSecretKey();
	ASSERT_TRUE(JWTHandler::addSigningKey("span-kid", residueKeySpan()).has_value());
	const auto token = JWTHandler::create("alice", {});
	EXPECT_EQ(jwt::decode(token).get_key_id(), "span-kid");
	EXPECT_TRUE(JWTHandler::validate(token));
	JWTHandler::clearSecretKey();
}

// ----------------------------------------------------------------------------
//  Key files (POSIX): owner and permission checks
// ----------------------------------------------------------------------------

#if defined(__unix__) || defined(__APPLE__)

namespace
{
	namespace fs = std::filesystem;

	/// Writes a file in the temp directory with the given permissions, and removes it on destruction.
	class TempKeyFile
	{
	public:
		TempKeyFile(const std::string& name, const std::string& content, fs::perms perms)
			: m_path(fs::temp_directory_path() / ("tk4cpp-jwt-test-" + name))
		{
			std::error_code ec;
			fs::remove(m_path, ec);
			{
				std::ofstream out(m_path, std::ios::binary);
				out << content;
			}
			fs::permissions(m_path, perms, fs::perm_options::replace);
		}
		~TempKeyFile()
		{
			std::error_code ec;
			fs::remove(m_path, ec);
		}
		TempKeyFile(const TempKeyFile&) = delete;
		TempKeyFile& operator=(const TempKeyFile&) = delete;

		const fs::path& path() const noexcept { return m_path; }

	private:
		fs::path m_path;
	};

	constexpr fs::perms kOwnerOnly = fs::perms::owner_read | fs::perms::owner_write;
	constexpr fs::perms kGroupReadable = kOwnerOnly | fs::perms::group_read;
	constexpr fs::perms kWorldReadable = kGroupReadable | fs::perms::others_read;
}

TEST(JWTHandlerFile, OwnerOnlyFileLoads)
{
	TempKeyFile file("owner-only", kKey, kOwnerOnly);
	JWTHandler::clearSecretKey();
	ASSERT_TRUE(JWTHandler::setSecretKeyFromFile(file.path()).has_value());
	EXPECT_TRUE(JWTHandler::validate(JWTHandler::create("alice", {})));
	JWTHandler::clearSecretKey();
}

TEST(JWTHandlerFile, GroupReadableFileIsRejected)
{
	TempKeyFile file("group-readable", kKey, kGroupReadable);
	const auto result = JWTHandler::setSecretKeyFromFile(file.path());
	ASSERT_FALSE(result.has_value());
	EXPECT_EQ(result.error(), KeyError::InsecureFile);
}

TEST(JWTHandlerFile, WorldReadableFileIsRejected)
{
	TempKeyFile file("world-readable", kKey, kWorldReadable);
	const auto result = JWTHandler::setSecretKeyFromFile(file.path());
	ASSERT_FALSE(result.has_value());
	EXPECT_EQ(result.error(), KeyError::InsecureFile);
}

TEST(JWTHandlerFile, MissingFileIsRejected)
{
	const auto result = JWTHandler::setSecretKeyFromFile(fs::path("/nonexistent/tk4cpp-jwt-key"));
	ASSERT_FALSE(result.has_value());
	EXPECT_EQ(result.error(), KeyError::FileError);
}

TEST(JWTHandlerFile, SymbolicLinkIsRejected)
{
	TempKeyFile target("link-target", kKey, kOwnerOnly);
	const fs::path link = fs::temp_directory_path() / "tk4cpp-jwt-test-link";
	std::error_code ec;
	fs::remove(link, ec);
	fs::create_symlink(target.path(), link);
	const auto result = JWTHandler::setSecretKeyFromFile(link);
	fs::remove(link, ec);
	ASSERT_FALSE(result.has_value());
	EXPECT_EQ(result.error(), KeyError::FileError);
}

TEST(JWTHandlerFile, TooShortAndEmptyKeysAreRejected)
{
	TempKeyFile shortKey("too-short", "short", kOwnerOnly);
	const auto shortResult = JWTHandler::setSecretKeyFromFile(shortKey.path());
	ASSERT_FALSE(shortResult.has_value());
	EXPECT_EQ(shortResult.error(), KeyError::TooShort);

	TempKeyFile emptyKey("empty", "", kOwnerOnly);
	const auto emptyResult = JWTHandler::setSecretKeyFromFile(emptyKey.path());
	ASSERT_FALSE(emptyResult.has_value());
	EXPECT_EQ(emptyResult.error(), KeyError::Empty);
}

TEST(JWTHandlerFile, OversizedFileIsRejected)
{
	TempKeyFile big("oversized", std::string(5000, 'x'), kOwnerOnly);
	const auto result = JWTHandler::setSecretKeyFromFile(big.path());
	ASSERT_FALSE(result.has_value());
	EXPECT_EQ(result.error(), KeyError::InvalidLength);
}

TEST(JWTHandlerFile, AddSigningKeyFromFileWritesKid)
{
	TempKeyFile file("with-kid", kKey, kOwnerOnly);
	JWTHandler::clearSecretKey();
	ASSERT_TRUE(JWTHandler::addSigningKeyFromFile("file-kid", file.path()).has_value());
	const auto token = JWTHandler::create("alice", {});
	EXPECT_EQ(jwt::decode(token).get_key_id(), "file-kid");
	EXPECT_TRUE(JWTHandler::validate(token));
	JWTHandler::clearSecretKey();
}

#endif

// ----------------------------------------------------------------------------
//  Memory protection of the key (Linux): mlock, MADV_DONTDUMP, policy
// ----------------------------------------------------------------------------

#if defined(__linux__)

namespace
{
	/// Bit of CAP_IPC_LOCK in the effective capability set (linux/capability.h).
	constexpr std::uint64_t kCapIpcLock = std::uint64_t{1} << 14;

	/// Reads one `Name: value kB` field of /proc/self/status, in kilobytes. Returns 0 when the field is absent.
	std::uint64_t statusKilobytes(const std::string& field)
	{
		std::ifstream in("/proc/self/status");
		std::string line;
		while (std::getline(in, line))
		{
			if (line.rfind(field + ":", 0) == 0)
				return std::stoull(line.substr(field.size() + 1));
		}
		return 0;
	}

	/// True when the effective capabilities of this process include CAP_IPC_LOCK, which lets mlock exceed RLIMIT_MEMLOCK.
	bool hasIpcLockCapability()
	{
		std::ifstream in("/proc/self/status");
		std::string line;
		while (std::getline(in, line))
		{
			if (line.rfind("CapEff:", 0) == 0)
				return (std::stoull(line.substr(7), nullptr, 16) & kCapIpcLock) != 0;
		}
		return false;
	}

	/// True when this process can lock at least one page: through CAP_IPC_LOCK, or a soft RLIMIT_MEMLOCK of one page or more.
	bool mayLockMemory()
	{
		if (hasIpcLockCapability())
			return true;
		rlimit limit{};
		return ::getrlimit(RLIMIT_MEMLOCK, &limit) == 0 && limit.rlim_cur >= 4096;
	}

	/// Counts the mappings whose VmFlags include `dd` (VM_DONTDUMP) in /proc/self/smaps.
	std::size_t dontDumpMappings()
	{
		std::ifstream in("/proc/self/smaps");
		std::string line;
		std::size_t count = 0;
		while (std::getline(in, line))
		{
			if (line.rfind("VmFlags:", 0) != 0)
				continue;
			std::istringstream flags(line.substr(8));
			std::string flag;
			while (flags >> flag)
			{
				if (flag == "dd")
				{
					++count;
					break;
				}
			}
		}
		return count;
	}

	/**
	 * @class MemlockLimitGuard
	 * @brief Sets the soft RLIMIT_MEMLOCK for the lifetime of the object and restores it afterwards.
	 */
	class MemlockLimitGuard final
	{
	public:
		/// @param soft The new soft limit, in bytes.
		explicit MemlockLimitGuard(rlim_t soft)
		{
			::getrlimit(RLIMIT_MEMLOCK, &m_saved);
			rlimit lowered = m_saved;
			lowered.rlim_cur = soft;
			::setrlimit(RLIMIT_MEMLOCK, &lowered);
		}
		MemlockLimitGuard(const MemlockLimitGuard&) = delete;
		MemlockLimitGuard& operator=(const MemlockLimitGuard&) = delete;
		/// Restores the saved limit.
		~MemlockLimitGuard() { ::setrlimit(RLIMIT_MEMLOCK, &m_saved); }
	private:
		/// The limit in force before the guard lowered it.
		rlimit m_saved{};
	};
}

TEST(JWTHandlerMemory, DefaultKeyMemoryPolicyIsBestEffortAndSettable)
{
	EXPECT_EQ(JWTHandler::keyMemoryPolicy(), KeyMemoryPolicy::BestEffort);
	JWTHandler::setKeyMemoryPolicy(KeyMemoryPolicy::Require);
	EXPECT_EQ(JWTHandler::keyMemoryPolicy(), KeyMemoryPolicy::Require);
	JWTHandler::setKeyMemoryPolicy(KeyMemoryPolicy::BestEffort);
}

// Detects AddressSanitizer for GCC (__SANITIZE_ADDRESS__) and Clang (__has_feature). The nested #if keeps
// GCC from parsing __has_feature(...) when it is not a macro.
#if defined(__SANITIZE_ADDRESS__)
#define TK4CPP_TEST_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define TK4CPP_TEST_ASAN 1
#endif
#endif

TEST_F(JWTHandlerKey, LockedSigningKeyIsCountedInVmLck)
{
#if defined(TK4CPP_TEST_ASAN)
	GTEST_SKIP() << "AddressSanitizer intercepts libc mlock(): it returns 0 without locking, so VmLck cannot show the lock. "
		"The plain build checks this test.";
#endif
	JWTHandler::clearSecretKey();
	if (!mayLockMemory())
		GTEST_SKIP() << "this process may not lock memory (no CAP_IPC_LOCK and RLIMIT_MEMLOCK below one page)";

	const auto before = statusKilobytes("VmLck");
	ASSERT_TRUE(JWTHandler::setSecretKey(residueKeySpan()).has_value());
	EXPECT_TRUE(JWTHandler::isSigningKeyLocked());
	EXPECT_GE(statusKilobytes("VmLck"), before + 4) << "the key page is not counted as locked memory";

	JWTHandler::clearSecretKey();
	EXPECT_FALSE(JWTHandler::isSigningKeyLocked());
	EXPECT_EQ(statusKilobytes("VmLck"), before) << "munlock did not run when the key was released";
}

TEST_F(JWTHandlerKey, KeyMappingIsExcludedFromCoreDumps)
{
	JWTHandler::clearSecretKey();
	const auto before = dontDumpMappings();
	ASSERT_TRUE(JWTHandler::setSecretKey(residueKeySpan()).has_value());
	EXPECT_EQ(dontDumpMappings(), before + 1) << "MADV_DONTDUMP is not applied to the key mapping";

	JWTHandler::clearSecretKey();
	EXPECT_EQ(dontDumpMappings(), before) << "the key mapping was not released";
}

TEST_F(JWTHandlerKey, RequireSucceedsWhenMemoryCanBeLocked)
{
	JWTHandler::clearSecretKey();
	if (!mayLockMemory())
		GTEST_SKIP() << "this process may not lock memory (no CAP_IPC_LOCK and RLIMIT_MEMLOCK below one page)";

	JWTHandler::setKeyMemoryPolicy(KeyMemoryPolicy::Require);
	ASSERT_TRUE(JWTHandler::setSecretKey(residueKeySpan()).has_value());
	EXPECT_TRUE(JWTHandler::isSigningKeyLocked());
}

TEST_F(JWTHandlerKey, RequireFailsWhenMemoryCannotBeLocked)
{
	if (hasIpcLockCapability())
		GTEST_SKIP() << "CAP_IPC_LOCK lets mlock ignore RLIMIT_MEMLOCK; this case needs a process without it";

	JWTHandler::clearSecretKey();
	MemlockLimitGuard limit(0);
	JWTHandler::setKeyMemoryPolicy(KeyMemoryPolicy::Require);

	const auto before = statusKilobytes("VmLck");
	const auto result = JWTHandler::setSecretKey(residueKeySpan());
	ASSERT_FALSE(result.has_value());
	EXPECT_EQ(result.error(), KeyError::MemoryLockFailed);
	EXPECT_FALSE(JWTHandler::hasSecretKey()) << "a rejected key must not be installed";
	EXPECT_EQ(statusKilobytes("VmLck"), before);
}

TEST_F(JWTHandlerKey, BestEffortKeepsTheKeyWhenLockingFails)
{
	if (hasIpcLockCapability())
		GTEST_SKIP() << "CAP_IPC_LOCK lets mlock ignore RLIMIT_MEMLOCK; this case needs a process without it";

	JWTHandler::clearSecretKey();
	MemlockLimitGuard limit(0);
	JWTHandler::setKeyMemoryPolicy(KeyMemoryPolicy::BestEffort);

	ASSERT_TRUE(JWTHandler::setSecretKey(residueKeySpan()).has_value());
	EXPECT_FALSE(JWTHandler::isSigningKeyLocked());
	EXPECT_TRUE(JWTHandler::validate(JWTHandler::create("alice", {})));
}

#endif

// ----------------------------------------------------------------------------
//  Residue of key bytes after clearSecretKey() (Linux: scans /proc/self/mem)
// ----------------------------------------------------------------------------

#if defined(__linux__)

namespace
{
	/**
	 * @class WritableMemoryScanner
	 * @brief Searches the writable memory of this process for a byte pattern.
	 * @details
	 * The scanner reads the writable mappings listed in /proc/self/maps through /proc/self/mem. The mappings are
	 * read again on every call to `count()`, because the key lives in a page mapping created after the scanner
	 * is constructed. The key is not on the heap, so this scan may allocate without hiding a key copy. The read
	 * buffer is allocated once, in the constructor.
	 */
	class WritableMemoryScanner final
	{
	public:
		/// Size of each read from /proc/self/mem.
		static constexpr std::size_t kChunk = std::size_t{1} << 20;
		/// Mappings larger than this are skipped. AddressSanitizer reserves a very large shadow region that
		/// is writable, and scanning it would take minutes. The heap and stack of the test are far smaller.
		static constexpr std::uintptr_t kMaxMappingBytes = std::uintptr_t{256} << 20;

		WritableMemoryScanner()
			: m_mem("/proc/self/mem", std::ios::binary)
			, m_buffer(kChunk)
		{
			m_readable = m_mem.good() && std::ifstream("/proc/self/maps").good();
		}

		/// @return False if /proc/self/maps or /proc/self/mem could not be opened.
		bool readable() const noexcept { return m_readable; }

		/**
		 * @brief Counts occurrences of a pattern in the writable mappings, as they are now.
		 * @param pattern The bytes to search for.
		 * @param size The pattern length.
		 * @return The number of matches. Unreadable parts of a mapping are skipped.
		 */
		std::size_t count(const unsigned char* pattern, std::size_t size)
		{
			loadWritableRanges();
			std::size_t total = 0;
			for (const auto& [start, end] : m_ranges)
			{
				std::uintptr_t addr = start;
				while (addr < end)
				{
					const auto n = static_cast<std::streamsize>(std::min<std::uintptr_t>(end - addr, kChunk));
					m_mem.clear();
					m_mem.seekg(static_cast<std::streamoff>(addr));
					m_mem.read(m_buffer.data(), n);
					const auto got = static_cast<std::size_t>(m_mem.gcount());
					if (got == 0)
						break;
					total += countOccurrences(m_buffer.data(), got, pattern, size);
					addr += got;
				}
			}
			return total;
		}

	private:
		/// Reads the writable mappings of /proc/self/maps into `m_ranges`.
		void loadWritableRanges()
		{
			m_ranges.clear();
			std::ifstream maps("/proc/self/maps");
			std::string line;
			while (std::getline(maps, line))
			{
				std::istringstream in(line);
				std::string range;
				std::string perms;
				in >> range >> perms;
				if (perms.size() < 2 || perms[0] != 'r' || perms[1] != 'w')
					continue;
				// The thread stack is skipped. Dead frames of earlier calls keep copies of key bytes that the
				// compiler spilled (Clang 20, libstdc++ 14, Linux): the module cannot wipe them. The heap and the
				// anonymous mappings, where the module allocates its own memory, are still scanned.
				if (line.find("[stack") != std::string::npos)
					continue;
				const auto dash = range.find('-');
				if (dash == std::string::npos)
					continue;
				const auto start = std::stoull(range.substr(0, dash), nullptr, 16);
				const auto end = std::stoull(range.substr(dash + 1), nullptr, 16);
				if (end - start > kMaxMappingBytes)
					continue;
				m_ranges.emplace_back(start, end);
			}
		}

		/// Counts matches of @p pattern in a buffer.
		static std::size_t countOccurrences(const char* data, std::size_t length, const unsigned char* pattern, std::size_t size)
		{
			if (size == 0 || length < size)
				return 0;

			const auto* first = reinterpret_cast<const unsigned char*>(data);
			const auto* last = first + length;
			std::size_t found = 0;
			for (const unsigned char* pos = first; pos + size <= last; ++pos)
			{
				if (std::equal(pattern, pattern + size, pos))
					++found;
			}
			return found;
		}

		/// Memory file of this process.
		std::ifstream m_mem;
		/// Read buffer, allocated once in the constructor.
		std::vector<char> m_buffer;
		/// Writable mappings as [start, end) address pairs, refreshed by each `count()`.
		std::vector<std::pair<std::uintptr_t, std::uintptr_t>> m_ranges;
		/// Whether the scanner can read this process's memory.
		bool m_readable = false;
	};
}

TEST(JWTHandlerMemory, KeyBytesDoNotRemainAfterClear)
{
	// The tail of the key is searched for: glibc overwrites the first 16 bytes of a freed small chunk with
	// allocator pointers, but the tail survives. The tail is 16 bytes, so a false match is not realistic.
	constexpr std::size_t kTail = 16;
	const unsigned char* tail = kResidueKey + (sizeof kResidueKey - kTail);

	WritableMemoryScanner scanner;
	if (!scanner.readable())
		GTEST_SKIP() << "/proc/self/maps or /proc/self/mem is not readable in this environment";

	JWTHandler::clearSecretKey();
	ASSERT_TRUE(JWTHandler::setSecretKey(residueKeySpan()).has_value());
	const auto token = JWTHandler::create("alice", {});
	ASSERT_TRUE(JWTHandler::validate(token));

	// Positive control: while the key is set, the scanner must see it.
	EXPECT_GT(scanner.count(tail, kTail), 0u) << "positive control failed: the scanner does not see the key while it is set";

	JWTHandler::clearSecretKey();
	EXPECT_EQ(scanner.count(tail, kTail), 0u) << "key bytes remain in writable memory after clearSecretKey()";
}

#endif
