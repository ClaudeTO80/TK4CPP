/**
 * @file CryptoTest.cpp
 * @brief GoogleTest suite for TK4CPP::Crypto.
 *
 * @details
 * Known-answer tests use vectors from the standards listed below. Every expected value was also
 * computed independently with Python's `hashlib` and `hmac` before being written here, so a
 * mismatch points at the module and not at a mistyped constant.
 *
 * - SHA-256: NIST FIPS 180-4 examples (empty, "abc", 448-bit, one million 'a').
 * - HMAC-SHA256: RFC 4231 test cases 1, 2 and 6 (key longer than the block size), plus empty key.
 * - HKDF-SHA256: RFC 5869 test cases 1 and 3, plus empty IKM and the maximum output length.
 *
 * Constant-time behaviour is not measured here: the JWT module holds the Welch t-test that
 * checks the timing of its comparison (`TK4CPP_JWT_TIMING=1`).
 *
 * @see include/TK4CPP/Crypto/Crypto.h
 */
#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "TK4CPP/Crypto/Crypto.h"

namespace crypto = TK4CPP::Crypto;

namespace {

/**
 * @brief Views a string's bytes as a read-only span of std::byte.
 *
 * @param s Text to view. The span is valid while @p s is alive.
 * @return The bytes of @p s.
 */
std::span<const std::byte> bytesOf(std::string_view s) {
    return {reinterpret_cast<const std::byte*>(s.data()), s.size()};
}

/**
 * @brief Builds a byte vector filled with one value.
 *
 * @param value Byte value.
 * @param count Number of bytes.
 * @return The vector.
 */
std::vector<std::byte> repeated(std::uint8_t value, std::size_t count) {
    return std::vector<std::byte>(count, static_cast<std::byte>(value));
}

/**
 * @brief Converts bytes to a lowercase hexadecimal string.
 *
 * @param bytes Bytes to encode.
 * @return Two hex digits per byte.
 */
std::string toHex(std::span<const std::byte> bytes) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const std::byte b : bytes) {
        const auto v = std::to_integer<unsigned>(b);
        out.push_back(kDigits[v >> 4]);
        out.push_back(kDigits[v & 0xf]);
    }
    return out;
}

/**
 * @brief Returns the bytes of a fixed-size digest as a span.
 *
 * @param d Digest to view.
 * @return A read-only span over the digest bytes.
 */
std::span<const std::byte> asBytes(const crypto::Digest& d) {
    return {reinterpret_cast<const std::byte*>(d.data()), d.size()};
}

} // namespace

// ─────────────────────────────────────────────
//  SHA-256
// ─────────────────────────────────────────────

/**
 * @brief Empty input hashes to the well-known SHA-256 of zero bytes.
 */
TEST(Sha256, EmptyInputMatchesNistVector) {
    auto d = crypto::sha256({});
    ASSERT_TRUE(d.has_value());
    EXPECT_EQ(toHex(asBytes(*d)), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
}

/**
 * @brief The FIPS 180-4 "abc" example.
 */
TEST(Sha256, AbcMatchesNistVector) {
    auto d = crypto::sha256(bytesOf("abc"));
    ASSERT_TRUE(d.has_value());
    EXPECT_EQ(toHex(asBytes(*d)), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

/**
 * @brief The 448-bit (56-byte) FIPS 180-4 example, which needs two compression blocks.
 */
TEST(Sha256, TwoBlockNistVector) {
    auto d = crypto::sha256(bytesOf("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"));
    ASSERT_TRUE(d.has_value());
    EXPECT_EQ(toHex(asBytes(*d)), "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

/**
 * @brief One million repetitions of 'a', the FIPS 180-4 long-message example.
 */
TEST(Sha256, OneMillionAMatchesNistVector) {
    const std::string million(1000000, 'a');
    auto d = crypto::sha256(bytesOf(million));
    ASSERT_TRUE(d.has_value());
    EXPECT_EQ(toHex(asBytes(*d)), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

/**
 * @brief A stream fed in uneven pieces, including empty ones, equals the one-shot digest.
 */
TEST(Sha256, StreamingMatchesOneShotForUnevenChunks) {
    const std::string msg = "The quick brown fox jumps over the lazy dog, several times over.";
    auto oneShot = crypto::sha256(bytesOf(msg));
    ASSERT_TRUE(oneShot.has_value());

    crypto::Sha256Stream stream;
    ASSERT_TRUE(stream.update(bytesOf(msg.substr(0, 1))).has_value());
    ASSERT_TRUE(stream.update({}).has_value());          // empty chunk is a no-op
    ASSERT_TRUE(stream.update(bytesOf(msg.substr(1, 63))).has_value());
    ASSERT_TRUE(stream.update(bytesOf(msg.substr(64))).has_value());
    auto streamed = stream.finish();
    ASSERT_TRUE(streamed.has_value());
    EXPECT_EQ(*streamed, *oneShot);
}

/**
 * @brief update() after finish() is rejected with InvalidState, and finish() cannot run twice.
 */
TEST(Sha256, UpdateAndFinishAfterFinishAreRejected) {
    crypto::Sha256Stream stream;
    ASSERT_TRUE(stream.finish().has_value());

    auto again = stream.update(bytesOf("x"));
    ASSERT_FALSE(again.has_value());
    EXPECT_EQ(again.error().code, crypto::ErrorCode::InvalidState);

    auto twice = stream.finish();
    ASSERT_FALSE(twice.has_value());
    EXPECT_EQ(twice.error().code, crypto::ErrorCode::InvalidState);
}

/**
 * @brief A moved-from stream reports InvalidState and does not crash.
 */
TEST(Sha256, MovedFromStreamReportsInvalidState) {
    crypto::Sha256Stream source;
    crypto::Sha256Stream target(std::move(source));
    ASSERT_TRUE(target.update(bytesOf("ok")).has_value());

    auto afterMove = source.update(bytesOf("x"));
    ASSERT_FALSE(afterMove.has_value());
    EXPECT_EQ(afterMove.error().code, crypto::ErrorCode::InvalidState);
    auto fin = source.finish();
    ASSERT_FALSE(fin.has_value());
    EXPECT_EQ(fin.error().code, crypto::ErrorCode::InvalidState);
}

// ─────────────────────────────────────────────
//  HMAC-SHA256
// ─────────────────────────────────────────────

/**
 * @brief RFC 4231 test case 1: 20-byte key of 0x0b, message "Hi There".
 */
TEST(HmacSha256, Rfc4231Case1) {
    const auto key = repeated(0x0b, 20);
    auto tag = crypto::hmacSha256(key, bytesOf("Hi There"));
    ASSERT_TRUE(tag.has_value());
    EXPECT_EQ(toHex(asBytes(*tag)), "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
}

/**
 * @brief RFC 4231 test case 2: key "Jefe".
 */
TEST(HmacSha256, Rfc4231Case2) {
    auto tag = crypto::hmacSha256(bytesOf("Jefe"), bytesOf("what do ya want for nothing?"));
    ASSERT_TRUE(tag.has_value());
    EXPECT_EQ(toHex(asBytes(*tag)), "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
}

/**
 * @brief RFC 4231 test case 6: a 131-byte key, longer than the 64-byte SHA-256 block, must be
 *        hashed first.
 */
TEST(HmacSha256, Rfc4231Case6KeyLongerThanBlock) {
    const auto key = repeated(0xaa, 131);
    auto tag = crypto::hmacSha256(
        key, bytesOf("Test Using Larger Than Block-Size Key - Hash Key First"));
    ASSERT_TRUE(tag.has_value());
    EXPECT_EQ(toHex(asBytes(*tag)), "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
}

/**
 * @brief An empty key and an empty message are accepted and produce a defined tag.
 */
TEST(HmacSha256, EmptyKeyAndMessage) {
    auto tag = crypto::hmacSha256({}, {});
    ASSERT_TRUE(tag.has_value());
    EXPECT_EQ(toHex(asBytes(*tag)), "b613679a0814d9ec772f95d778c35fc5ff1697c493715653c6c712144292c5ad");
}

// ─────────────────────────────────────────────
//  HKDF-SHA256
// ─────────────────────────────────────────────

/**
 * @brief RFC 5869 test case 1: IKM of 22 bytes, salt 0x00..0x0c, info 0xf0..0xf9, length 42.
 */
TEST(HkdfSha256, Rfc5869Case1) {
    const auto ikm = repeated(0x0b, 22);
    std::vector<std::byte> salt;
    for (std::uint8_t i = 0x00; i <= 0x0c; ++i) salt.push_back(static_cast<std::byte>(i));
    std::vector<std::byte> info;
    for (std::uint8_t i = 0xf0; i <= 0xf9; ++i) info.push_back(static_cast<std::byte>(i));

    auto okm = crypto::hkdfSha256(ikm, salt, info, 42);
    ASSERT_TRUE(okm.has_value());
    EXPECT_EQ(toHex(*okm),
              "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865");
}

/**
 * @brief RFC 5869 test case 3: empty salt and empty info.
 */
TEST(HkdfSha256, Rfc5869Case3EmptySaltAndInfo) {
    const auto ikm = repeated(0x0b, 22);
    auto okm = crypto::hkdfSha256(ikm, {}, {}, 42);
    ASSERT_TRUE(okm.has_value());
    EXPECT_EQ(toHex(*okm),
              "8da4e775a563c18f715f802a063c5a31b8a11f5c5ee1879ec3454e5f3c738d2d9d201395faa4b61a96c8");
}

/**
 * @brief An empty IKM is accepted and produces the value computed by the reference implementation.
 */
TEST(HkdfSha256, EmptyIkm) {
    auto okm = crypto::hkdfSha256({}, {}, {}, 32);
    ASSERT_TRUE(okm.has_value());
    EXPECT_EQ(toHex(*okm), "eb70f01dede9afafa449eee1b1286504e1f62388b3f7dd4f956697b0e828fe18");
}

/**
 * @brief The maximum output length is accepted; one more byte is rejected with InvalidLength.
 */
TEST(HkdfSha256, LengthLimitIsEnforced) {
    const auto ikm = repeated(0x01, 16);
    auto maxOut = crypto::hkdfSha256(ikm, {}, {}, crypto::kHkdfSha256MaxLength);
    ASSERT_TRUE(maxOut.has_value());
    EXPECT_EQ(maxOut->size(), 8160u);

    auto tooLong = crypto::hkdfSha256(ikm, {}, {}, crypto::kHkdfSha256MaxLength + 1);
    ASSERT_FALSE(tooLong.has_value());
    EXPECT_EQ(tooLong.error().code, crypto::ErrorCode::InvalidLength);
}

/**
 * @brief A zero-length request returns an empty vector without calling OpenSSL.
 */
TEST(HkdfSha256, ZeroLengthReturnsEmpty) {
    auto okm = crypto::hkdfSha256(repeated(0x01, 16), {}, {}, 0);
    ASSERT_TRUE(okm.has_value());
    EXPECT_TRUE(okm->empty());
}

// ─────────────────────────────────────────────
//  Random bytes
// ─────────────────────────────────────────────

/**
 * @brief The returned vector has exactly the requested size, for several sizes.
 */
TEST(Random, ReturnsRequestedLength) {
    for (std::size_t n : {std::size_t{0}, std::size_t{1}, std::size_t{32}, std::size_t{4096}}) {
        auto r = crypto::randomBytes(n);
        ASSERT_TRUE(r.has_value()) << "n=" << n;
        EXPECT_EQ(r->size(), n);
    }
}

/**
 * @brief Two 32-byte draws differ. The probability of a false failure is 2^-256.
 */
TEST(Random, TwoDrawsDiffer) {
    auto a = crypto::randomBytes(32);
    auto b = crypto::randomBytes(32);
    ASSERT_TRUE(a.has_value());
    ASSERT_TRUE(b.has_value());
    EXPECT_NE(*a, *b);
}

/**
 * @brief A request above INT_MAX bytes is rejected before any allocation happens.
 */
TEST(Random, RejectsCountAboveIntMax) {
    auto r = crypto::randomBytes(static_cast<std::size_t>(std::numeric_limits<int>::max()) + 1);
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error().code, crypto::ErrorCode::InvalidLength);
}

// ─────────────────────────────────────────────
//  Constant-time comparison and wipe
// ─────────────────────────────────────────────

/**
 * @brief Equal ranges compare equal; the same bytes in a different buffer also compare equal.
 */
TEST(Secure, ConstantTimeEqualAcceptsEqualBytes) {
    const std::string a = "signature-bytes";
    const std::string b = "signature-bytes";
    EXPECT_TRUE(crypto::constantTimeEqual(bytesOf(a), bytesOf(b)));
}

/**
 * @brief A difference in the first byte or in the last byte is detected.
 */
TEST(Secure, ConstantTimeEqualDetectsFirstAndLastByteDifference) {
    const std::string base = "signature-bytes";
    std::string first = base;
    first[0] = 'X';
    std::string last = base;
    last.back() = 'X';
    EXPECT_FALSE(crypto::constantTimeEqual(bytesOf(base), bytesOf(first)));
    EXPECT_FALSE(crypto::constantTimeEqual(bytesOf(base), bytesOf(last)));
}

/**
 * @brief Ranges of different length are never equal, even when one is a prefix of the other.
 */
TEST(Secure, ConstantTimeEqualRejectsDifferentLengths) {
    EXPECT_FALSE(crypto::constantTimeEqual(bytesOf("abc"), bytesOf("abcd")));
    EXPECT_FALSE(crypto::constantTimeEqual(bytesOf("abcd"), bytesOf("abc")));
}

/**
 * @brief Two empty ranges are equal, and an empty and a non-empty range are not.
 */
TEST(Secure, ConstantTimeEqualHandlesEmptyRanges) {
    EXPECT_TRUE(crypto::constantTimeEqual({}, {}));
    EXPECT_FALSE(crypto::constantTimeEqual({}, bytesOf("a")));
}

/**
 * @brief secureWipe() sets every byte to zero, and an empty span is a no-op.
 */
TEST(Secure, WipeZeroesBuffer) {
    std::vector<std::byte> secret = repeated(0xa5, 64);
    crypto::secureWipe(secret);
    for (const std::byte b : secret) {
        ASSERT_EQ(std::to_integer<int>(b), 0);
    }
    crypto::secureWipe({});  // must not crash
}

// ─────────────────────────────────────────────
//  Errors
// ─────────────────────────────────────────────

/**
 * @brief toString() returns the documented name for each error code.
 */
TEST(Error, ToStringNamesEveryCode) {
    EXPECT_EQ(crypto::toString(crypto::ErrorCode::OpenSslFailure), "OpenSslFailure");
    EXPECT_EQ(crypto::toString(crypto::ErrorCode::InvalidLength), "InvalidLength");
    EXPECT_EQ(crypto::toString(crypto::ErrorCode::InvalidState), "InvalidState");
}
