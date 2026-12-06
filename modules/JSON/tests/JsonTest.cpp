/**
 * @file JsonTest.cpp
 * @brief GoogleTest suite for TK4CPP::JSON. The same suite runs with either backend.
 * @details Tests that depend on backend-specific behaviour check `backend()` and assert the
 *          documented behaviour of that backend, so a failure always points at one of the backends.
 */
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>

#include <gtest/gtest.h>

#include "TK4CPP/JSON/Json.h"
#include "TK4CPP/JSON/Value.h"

namespace JSON = TK4CPP::JSON;
using JSON::ErrorCode;
using JSON::Value;

namespace {

/** @brief Parses @p text and fails the test if it does not parse. */
Value mustParse(std::string_view text) {
    auto r = JSON::parse(text);
    EXPECT_TRUE(r.has_value()) << "failed to parse: " << text
                               << (r.has_value() ? "" : " -> " + r.error().message);
    return r.has_value() ? *r : Value{};
}

/**
 * @brief Tells whether @p text is rejected with ErrorCode::ParseError.
 * @param text The input to parse.
 * @return `false` if the text parses or fails with a different code.
 */
bool isParseError(std::string_view text) {
    auto r = JSON::parse(text);
    return !r.has_value() && r.error().code == ErrorCode::ParseError;
}

} // namespace

// ─────────────────────────────────────────────
//  Error type
// ─────────────────────────────────────────────

TEST(JsonError, ToStringNamesEveryCode) {
    EXPECT_EQ(JSON::toString(ErrorCode::ParseError), "ParseError");
    EXPECT_EQ(JSON::toString(ErrorCode::TypeMismatch), "TypeMismatch");
    EXPECT_EQ(JSON::toString(ErrorCode::KeyNotFound), "KeyNotFound");
    EXPECT_EQ(JSON::toString(ErrorCode::IndexOutOfRange), "IndexOutOfRange");
    EXPECT_EQ(JSON::toString(ErrorCode::OutOfRange), "OutOfRange");
}

TEST(JsonBackend, NameIsOneOfTheSupportedBackends) {
    const auto name = JSON::backend();
    EXPECT_TRUE(name == "jsoncpp" || name == "picojson" || name == "nlohmann") << name;
}

// ─────────────────────────────────────────────
//  Construction and type queries
// ─────────────────────────────────────────────

TEST(JsonValue, DefaultIsNull) {
    Value v;
    EXPECT_TRUE(v.isNull());
    EXPECT_EQ(v.type(), Value::Type::Null);
    EXPECT_EQ(v.size(), 0u);
}

TEST(JsonValue, ScalarConstructorsSelectTheRightType) {
    EXPECT_EQ(Value{true}.type(), Value::Type::Bool);
    EXPECT_EQ(Value{std::int64_t{7}}.type(), Value::Type::Integer);
    EXPECT_EQ(Value{7}.type(), Value::Type::Integer);
    EXPECT_EQ(Value{7.5}.type(), Value::Type::Real);
    EXPECT_EQ(Value{"text"}.type(), Value::Type::String);
    EXPECT_EQ(Value{std::string{"text"}}.type(), Value::Type::String);
    EXPECT_EQ(Value{Value::Array{}}.type(), Value::Type::Array);
    EXPECT_EQ(Value{Value::Object{}}.type(), Value::Type::Object);
}

TEST(JsonValue, AccessorsReturnTypeMismatchOnWrongKind) {
    const Value s{"text"};
    EXPECT_EQ(s.asBool().error().code, ErrorCode::TypeMismatch);
    EXPECT_EQ(s.asInt64().error().code, ErrorCode::TypeMismatch);
    EXPECT_EQ(s.asDouble().error().code, ErrorCode::TypeMismatch);
    EXPECT_EQ(s.asArray().error().code, ErrorCode::TypeMismatch);
    EXPECT_EQ(s.asObject().error().code, ErrorCode::TypeMismatch);
    EXPECT_EQ(Value{true}.asString().error().code, ErrorCode::TypeMismatch);
}

TEST(JsonValue, IntegerAccessorAcceptsIntegralRealAndRejectsFraction) {
    EXPECT_EQ(Value{2.0}.asInt64().value(), 2);
    EXPECT_EQ(Value{-3.0}.asInt64().value(), -3);
    EXPECT_EQ(Value{2.5}.asInt64().error().code, ErrorCode::OutOfRange);
    EXPECT_EQ(Value{1e300}.asInt64().error().code, ErrorCode::OutOfRange);
    EXPECT_EQ(Value{std::numeric_limits<double>::quiet_NaN()}.asInt64().error().code,
              ErrorCode::OutOfRange);
}

TEST(JsonValue, DoubleAccessorAcceptsIntegerAndReal) {
    EXPECT_DOUBLE_EQ(Value{std::int64_t{5}}.asDouble().value(), 5.0);
    EXPECT_DOUBLE_EQ(Value{0.25}.asDouble().value(), 0.25);
}

// ─────────────────────────────────────────────
//  Containers
// ─────────────────────────────────────────────

TEST(JsonValue, ObjectSetAndGet) {
    Value obj{Value::Object{}};
    ASSERT_TRUE(obj.set("name", Value{"TK4CPP"}).has_value());
    ASSERT_TRUE(obj.set("version", Value{std::int64_t{1}}).has_value());

    EXPECT_EQ(obj.size(), 2u);
    EXPECT_TRUE(obj.contains("name"));
    EXPECT_FALSE(obj.contains("missing"));
    EXPECT_EQ(obj.get("name")->get().asString().value(), "TK4CPP");
    EXPECT_EQ(obj.get("version")->get().asInt64().value(), 1);
}

TEST(JsonValue, ObjectMissingKeyIsKeyNotFound) {
    Value obj{Value::Object{}};
    EXPECT_EQ(obj.get("nope").error().code, ErrorCode::KeyNotFound);
}

TEST(JsonValue, ArrayPushAndAt) {
    Value arr{Value::Array{}};
    ASSERT_TRUE(arr.push(Value{std::int64_t{10}}).has_value());
    ASSERT_TRUE(arr.push(Value{std::int64_t{20}}).has_value());

    EXPECT_EQ(arr.size(), 2u);
    EXPECT_EQ(arr.at(0)->get().asInt64().value(), 10);
    EXPECT_EQ(arr.at(1)->get().asInt64().value(), 20);
    EXPECT_EQ(arr.at(2).error().code, ErrorCode::IndexOutOfRange);
}

TEST(JsonValue, MutatorsRejectWrongKind) {
    Value arr{Value::Array{}};
    Value obj{Value::Object{}};
    EXPECT_EQ(arr.set("k", Value{1}).error().code, ErrorCode::TypeMismatch);
    EXPECT_EQ(obj.push(Value{1}).error().code, ErrorCode::TypeMismatch);
    EXPECT_EQ(Value{1}.push(Value{2}).error().code, ErrorCode::TypeMismatch);
    EXPECT_EQ(Value{1}.at(0).error().code, ErrorCode::TypeMismatch);
    EXPECT_EQ(Value{1}.get("k").error().code, ErrorCode::TypeMismatch);
    EXPECT_FALSE(Value{1}.contains("k"));
}

TEST(JsonValue, EqualityIsStructural) {
    EXPECT_EQ(Value{"a"}, Value{"a"});
    EXPECT_NE(Value{"a"}, Value{"b"});
    EXPECT_NE(Value{1}, Value{1.5});
    EXPECT_EQ(Value{}, Value{});
}

// ─────────────────────────────────────────────
//  Parsing
// ─────────────────────────────────────────────

TEST(JsonParse, Scalars) {
    EXPECT_TRUE(mustParse("null").isNull());
    EXPECT_TRUE(mustParse("true").asBool().value());
    EXPECT_FALSE(mustParse("false").asBool().value());
    EXPECT_EQ(mustParse("42").asInt64().value(), 42);
    EXPECT_EQ(mustParse("-7").asInt64().value(), -7);
    EXPECT_DOUBLE_EQ(mustParse("2.5").asDouble().value(), 2.5);
    EXPECT_EQ(mustParse("\"text\"").asString().value(), "text");
}

TEST(JsonParse, NestedDocument) {
    const Value doc = mustParse(R"({"name":"TK4CPP","tags":["a","b"],"meta":{"ok":true,"n":3}})");
    EXPECT_EQ(doc.get("name")->get().asString().value(), "TK4CPP");
    EXPECT_EQ(doc.get("tags")->get().size(), 2u);
    EXPECT_EQ(doc.get("tags")->get().at(1)->get().asString().value(), "b");
    EXPECT_TRUE(doc.get("meta")->get().get("ok")->get().asBool().value());
    EXPECT_EQ(doc.get("meta")->get().get("n")->get().asInt64().value(), 3);
}

TEST(JsonParse, WhitespaceAroundTopLevelValueIsAllowed) {
    EXPECT_EQ(mustParse("  \n\t 5 \r\n").asInt64().value(), 5);
}

TEST(JsonParse, DuplicateKeysLastWins) {
    const Value doc = mustParse(R"({"a":1,"a":2})");
    EXPECT_EQ(doc.get("a")->get().asInt64().value(), 2);
}

TEST(JsonParse, MalformedInputIsParseError) {
    EXPECT_TRUE(isParseError(""));
    EXPECT_TRUE(isParseError("{"));
    EXPECT_TRUE(isParseError("[1,]"));
    EXPECT_TRUE(isParseError("{\"a\" 1}"));
    EXPECT_TRUE(isParseError("tru"));
}

TEST(JsonParse, TrailingGarbageIsParseError) {
    EXPECT_TRUE(isParseError("{\"a\":1} x"));
    EXPECT_TRUE(isParseError("1 2"));
}

TEST(JsonParse, CommentsAreRejected) {
    EXPECT_TRUE(isParseError("// comment\n1"));
    EXPECT_TRUE(isParseError("/* c */ 1"));
}

TEST(JsonParse, SpecialFloatsAndSingleQuotesAreRejected) {
    EXPECT_TRUE(isParseError("NaN"));
    EXPECT_TRUE(isParseError("Infinity"));
    EXPECT_TRUE(isParseError("'a'"));
}

TEST(JsonParse, ErrorMessageIsNotEmpty) {
    const auto r = JSON::parse("{");
    ASSERT_FALSE(r.has_value());
    EXPECT_FALSE(r.error().message.empty());
}

TEST(JsonParse, StringEscapesAreDecodedToUtf8) {
    const Value v = mustParse(R"("line\nTab\t\"q\" é")");
    EXPECT_EQ(v.asString().value(), std::string("line\nTab\t\"q\" \xC3\xA9"));
}

TEST(JsonParse, UnicodeEscapeOfSurrogatePairIsDecoded) {
    // U+1F600 GRINNING FACE, written as a UTF-16 surrogate pair in the input.
    const Value v = mustParse(R"("😀")");
    EXPECT_EQ(v.asString().value(), std::string("\xF0\x9F\x98\x80"));
}

TEST(JsonParse, LargeIntegerPrecisionIsBackendDependent) {
    constexpr std::string_view text = "9007199254740993"; // 2^53 + 1
    const Value v = mustParse(text);
    if (JSON::backend() == "picojson") {
        // picojson stores numbers as double: 2^53 + 1 rounds to 2^53.
        EXPECT_EQ(v.asInt64().value(), 9007199254740992LL);
    } else {
        // jsoncpp and nlohmann/json keep 64-bit integers exact.
        EXPECT_EQ(v.asInt64().value(), 9007199254740993LL);
    }
}

TEST(JsonParse, UnsignedBeyondInt64IsReal) {
    const Value v = mustParse("18446744073709551615");
    EXPECT_TRUE(v.isReal());
    EXPECT_NEAR(v.asDouble().value(), 1.8446744073709552e19, 1e6);
}

TEST(JsonParse, IntegralRealNumbersReadAsInt64) {
    EXPECT_EQ(mustParse("2.0").asInt64().value(), 2);
    EXPECT_EQ(mustParse("1e3").asInt64().value(), 1000);
}

TEST(JsonParse, DeepNestingLimitIsBackendDependent) {
    if (JSON::backend() != "jsoncpp") {
        GTEST_SKIP() << "nesting limit is only enforced by the jsoncpp backend";
    }
    const std::string deep(1500, '[');
    EXPECT_TRUE(isParseError(deep));
}

// ─────────────────────────────────────────────
//  Serialization
// ─────────────────────────────────────────────

TEST(JsonSerialize, CompactOutputHasSortedKeysAndNoWhitespace) {
    const Value doc = mustParse(R"({"b":[1,2.5,"x"],"a":true})");
    EXPECT_EQ(JSON::serialize(doc), R"({"a":true,"b":[1,2.5,"x"]})");
}

TEST(JsonSerialize, EmptyContainers) {
    EXPECT_EQ(JSON::serialize(Value{Value::Object{}}), "{}");
    EXPECT_EQ(JSON::serialize(Value{Value::Array{}}), "[]");
}

TEST(JsonSerialize, NullAndScalars) {
    EXPECT_EQ(JSON::serialize(Value{}), "null");
    EXPECT_EQ(JSON::serialize(Value{false}), "false");
    EXPECT_EQ(JSON::serialize(Value{std::int64_t{-12}}), "-12");
}

TEST(JsonSerialize, NonFiniteRealsBecomeNull) {
    EXPECT_EQ(JSON::serialize(Value{std::numeric_limits<double>::quiet_NaN()}), "null");
    EXPECT_EQ(JSON::serialize(Value{std::numeric_limits<double>::infinity()}), "null");
}

TEST(JsonSerialize, PrettyOutputRoundTripsToTheSameValue) {
    const Value doc = mustParse(R"({"a":[1,{"b":null}],"c":"d"})");
    const std::string pretty = JSON::serialize(doc, {.pretty = true});
    EXPECT_NE(pretty.find('\n'), std::string::npos);
    EXPECT_EQ(mustParse(pretty), doc);
}

TEST(JsonSerialize, ControlCharactersAreEscapedAndRoundTrip) {
    const Value original{std::string("a\x01" "b\n\"c\\")};
    const std::string text = JSON::serialize(original);
    EXPECT_EQ(text.find('\x01'), std::string::npos);
    EXPECT_EQ(mustParse(text), original);
}

TEST(JsonSerialize, Utf8IsRoundTripped) {
    const Value original{std::string("caff\xC3\xA8 \xE2\x98\x83")}; // "caffè ☃"
    EXPECT_EQ(mustParse(JSON::serialize(original)), original);
}

TEST(JsonSerialize, ObjectMembersAreSortedByKey) {
    Value obj{Value::Object{}};
    ASSERT_TRUE(obj.set("zeta", Value{1}).has_value());
    ASSERT_TRUE(obj.set("alpha", Value{2}).has_value());
    EXPECT_EQ(JSON::serialize(obj), R"({"alpha":2,"zeta":1})");
}

TEST(JsonRoundTrip, ParseSerializeParseIsStable) {
    const std::string source =
        R"({"list":[true,false,null,0,-1,3.25,"s"],"nested":{"k":{"deep":[[]]}}})";
    const Value first = mustParse(source);
    const Value second = mustParse(JSON::serialize(first));
    EXPECT_EQ(first, second);
}
