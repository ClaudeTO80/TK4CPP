/**
 * @file JWTHandler.h
 * @brief Creation and validation of JSON Web Tokens (HS256).
 * @details
 * This header declares `TK4CPP::JWT::JWTHandler`, a static-only facade that creates and validates
 * compact JSON Web Tokens (JWT, RFC 7519) in the JWS compact serialization (RFC 7515) signed with the
 * `HS256` algorithm (HMAC with SHA-256, RFC 2104). The implementation is in `src/JWTHandler.cpp`. It
 * delegates encoding, signing and claim checks to the vendored, header-only jwt-cpp library, which is
 * not part of the public interface of this module.
 *
 * The signing key is not part of the source code. It is injected at run time with
 * `JWTHandler::setSecretKey()` and must be set before a token is created or validated.
 * Read the class documentation before using the module.
 * @since 0.1.0
 */

#pragma once

#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "TK4CPP/JWT/Export.h"

/**
 * @namespace TK4CPP
 * @brief Root namespace of the TK4CPP framework.
 */
namespace TK4CPP
{
	/**
	 * @namespace TK4CPP::JWT
	 * @brief JSON Web Token creation and validation (HS256).
	 */
	namespace JWT
	{
		/**
		 * @enum KeyMemoryPolicy
		 * @brief How strictly the memory of a signing key must be protected.
		 * @details
		 * The protections are `mlock` (the key pages stay in RAM and are not swapped to disk) and
		 * `MADV_DONTDUMP` (the key pages are left out of core dumps). Both are Linux and POSIX facilities.
		 * The policy applies to the keys created after `JWTHandler::setKeyMemoryPolicy()` is called.
		 */
		enum class KeyMemoryPolicy
		{
			BestEffort,	///< Try both protections. A key whose lock fails is kept unlocked. See `JWTHandler::isSigningKeyLocked()`.
			Require		///< Both protections must succeed. Otherwise the key is rejected with `KeyError::MemoryLockFailed`.
		};

		/**
		 * @enum KeyError
		 * @brief Reasons why a signing key is rejected by `JWTHandler::setSecretKey()`.
		 */
		enum class KeyError
		{
			Empty,			///< The key or the master secret is an empty string.
			TooShort,		///< The key is shorter than `JWTHandler::minSecretKeyBytes` bytes.
			InvalidKeyId,	///< The key id is empty or longer than 256 bytes.
			InvalidLength,	///< The requested derived-key length is 0 or above the HKDF limit of 255 * 32 bytes.
			RandomFailure,	///< OpenSSL could not produce random bytes.
			KdfFailure,		///< OpenSSL could not derive the key (HKDF).
			FileError,		///< The key file could not be opened, read, or is not a regular file, or is a symbolic link.
			InsecureFile,	///< The key file is not owned by the effective user, or is readable by the group or others.
			Unsupported,		///< Reserved. The key file loader is implemented on POSIX and Windows, so it is not returned.
			MemoryLockFailed	///< The key memory could not be locked or excluded from core dumps, and the policy is `KeyMemoryPolicy::Require`.
		};

		/**
		 * @class JWTHandler
		 * @brief A utility class for handling JSON Web Tokens (JWT).
		 * @details
		 * `JWTHandler` is a `final` facade with only static members. It has no constructors and no
		 * per-object state. It issues tokens with `create()` and checks them with `validate()` and
		 * `getUser()`. The process-wide state is the signing key, set with `setSecretKey()` and removed
		 * with `clearSecretKey()`, and the default token lifetime, set with `setTokenDuration()`.
		 *
		 * @par Signing key
		 * The key is a byte string held in memory for the lifetime of the process, or until it is
		 * replaced or cleared. Its value is never written to the source, the binary or the logs by this
		 * module. The key must come from a secret store, an environment variable or a protected
		 * configuration file, and it must be at least `minSecretKeyBytes` bytes long. Tokens signed with a
		 * key are rejected after the key is replaced, so a rotation invalidates all tokens issued before it.
		 *
		 * @par Token structure
		 * A token is three base64url strings joined by dots: `header.payload.signature`. The header is
		 * the JOSE header and the payload is the claim set. The signature is the HMAC of the first two
		 * parts. The next diagram shows the three parts and what `create()` writes into them.
		 * @dot
		 * digraph token_structure {
		 *   rankdir=LR;
		 *   node [shape=box, fontname="Helvetica", fontsize=10];
		 *   edge [fontname="Helvetica", fontsize=9];
		 *   token [label="token = part1 . part2 . part3", shape=ellipse];
		 *   h [label="part 1: header\nbase64url(JSON)"];
		 *   p [label="part 2: payload\nbase64url(JSON)"];
		 *   s [label="part 3: signature\nbase64url(32 bytes)"];
		 *   hc [label="alg = HS256\ntyp = JWS"];
		 *   pc [label="exp, nbf, iss, user, roles"];
		 *   sc [label="HMAC-SHA256(key, part1 . part2)"];
		 *   token -> h [label="1st segment"];
		 *   token -> p [label="2nd segment"];
		 *   token -> s [label="3rd segment"];
		 *   h -> hc [label="holds"];
		 *   p -> pc [label="holds"];
		 *   s -> sc [label="computed over parts 1 and 2"];
		 * }
		 * @enddot
		 *
		 * @par Encoding and signing
		 * The encoding is base64url without padding (RFC 7515, section 2). The formulas below describe
		 * the bytes produced by `create()`. Let `H` be the header JSON, `P` the payload JSON,
		 * `K` the bytes of the secret key set with `setSecretKey()`, and `||` the concatenation of bytes.
		 * \f[ \mathrm{b64u}(x) = \mathrm{base64}(x)\ \text{with}\ \texttt{+}\to\texttt{-},\quad \texttt{/}\to\texttt{\_},\quad \text{trailing}\ \texttt{=}\ \text{removed} \f]
		 * \f[ S = \mathrm{b64u}(H)\ \Vert\ \texttt{.}\ \Vert\ \mathrm{b64u}(P) \f]
		 * \f[ \sigma = \mathrm{HMAC\text{-}SHA256}_{K}(S) \f]
		 * \f[ T = S\ \Vert\ \texttt{.}\ \Vert\ \mathrm{b64u}(\sigma) \f]
		 *
		 * The signing input `S` is the ASCII text of the first two segments, so the MAC covers the
		 * base64url text and not the decoded JSON. This is what RFC 7515 requires for JWS.
		 *
		 * @par Claims written by create()
		 * - `exp`: the issue time plus the lifetime, in whole seconds since the Unix epoch.
		 * - `nbf`: the issue time, in whole seconds since the Unix epoch.
		 * - `iat`: the issue time, in whole seconds since the Unix epoch. Equal to `nbf`.
		 * - `jti`: a fresh 128-bit random identifier, as 32 lowercase hexadecimal characters.
		 * - `iss`: the issuer set by `setIssuer()`, `auth0` by default.
		 * - `user`: the username passed to `create()`.
		 * - `roles`: a JSON array of strings, in the order given to `create()`.
		 *
		 * The header is `{"alg":"HS256","typ":"JWS"}`. No `sub` or `aud` claim is written.
		 *
		 * @par Verification
		 * A token is accepted only if all of the following hold. The sequence is detailed in
		 * `validate(const std::string&, const std::string&, const std::map<std::string, std::string>&)`.
		 * \f[ \mathrm{valid}(T) \iff \mathrm{alg}(H) = \texttt{HS256} \wedge \mathrm{HMAC}_{K}(S) = \sigma \wedge \mathrm{time}(P, t_{now}) \wedge \mathrm{match}(P, \mathit{issuer}, C) \f]
		 * Here `t_now` is the current system time, `time(P, t_now)` holds when the
		 * time claims present in `P` pass, and `match(P, issuer, C)` holds when
		 * the issuer and the required claims `C` match. The time checks are:
		 * \f$ t_{now} \le \mathit{exp} \f$ (token not expired, leeway 0), and
		 * \f[ t_{now} \ge \mathit{nbf} \f]
		 * The leeway is 0 in the module, so the comparisons are exact.
		 *
		 * @par Lifetime
		 * When `create()` is given a lifetime `D` in whole seconds, the two time claims satisfy
		 * \f[ \mathit{exp} - \mathit{nbf} = D \f]
		 * Both values are truncated to whole seconds when they are stored, so the relation holds exactly.
		 *
		 * @warning If no key is set, `create()` throws `std::logic_error`, and `validate()` and `getUser()`
		 * reject every token. A missing key is never replaced by a default key.
		 *
		 * @warning `validate()` checks the issuer only when the caller passes a non-empty issuer, and
		 * `validate(token)` and `getUser()` do not check it at all. A caller that accepts tokens from more than
		 * one issuer must compare `iss` itself.
		 *
		 * @note The module does not keep a record of issued tokens, so it cannot refuse a single token before it
		 * expires. `jti` and `iat` let the caller do that: store the identifiers or the issue times it wants to
		 * refuse, and check them after validate(). The module itself does not detect replays.
		 *
		 * @todo Consider reading the key from an environment variable as a convenience. Today the caller must
		 * read it and pass it to `setSecretKey()`.
		 *
		 * @par References
		 * - RFC 7519, [JSON Web Token (JWT)](https://www.rfc-editor.org/rfc/rfc7519)
		 * - RFC 7515, [JSON Web Signature (JWS)](https://www.rfc-editor.org/rfc/rfc7515)
		 * - RFC 7518, [JSON Web Algorithms (JWA)](https://www.rfc-editor.org/rfc/rfc7518), section 3.2 (HS256 key length)
		 * - RFC 2104, [HMAC: Keyed-Hashing for Message Authentication](https://www.rfc-editor.org/rfc/rfc2104)
		 *
		 * @sa create(), validate(), getUser(), setSecretKey(), setTokenDuration()
		 */
		class TK4CPP_JWT_EXPORT JWTHandler final
		{
		public:
			/**
			 * @brief Minimum length of the signing key, in bytes.
			 * @details
			 * RFC 7518, section 3.2, requires an HMAC key of at least as many bits as the hash output.
			 * For HS256 that is 256 bits, which is 32 bytes.
			 */
			static constexpr std::size_t minSecretKeyBytes = 32;

			/**
			 * @brief Sets the signing key used by `create()` and checked by `validate()`.
			 * @details
			 * Replaces any key set before. Tokens signed with the previous key are rejected after this call.
			 * The key is copied into the module, so the caller may destroy its own copy afterwards.
			 *
			 * @param key The secret key. Its bytes are used as the HMAC key.
			 * @return An empty value on success, or a `KeyError` describing why the key was rejected. On
			 * failure the previously set key, if any, is kept.
			 * @post If the call succeeds, `hasSecretKey()` returns true.
			 * @note The function does not check the entropy of the key. A key that is long but predictable
			 * is accepted. Generate the key with a cryptographically secure random source.
			 * @note The key is stored in its own page mapping, which is locked in RAM and excluded from core dumps
			 * when the policy allows it, and it is wiped and unmapped when it is replaced or cleared. Set the policy with
			 * `setKeyMemoryPolicy()` before the call.
			 * @sa clearSecretKey(), hasSecretKey(), minSecretKeyBytes
			 */
			static std::expected<void, KeyError> setSecretKey(std::string key);

			/**
			 * @brief Sets the signing key from bytes the caller already holds, without a `std::string` copy.
			 * @details
			 * Same rules as `setSecretKey(std::string)`. The bytes are copied into the module, and the caller's
			 * span is neither changed nor wiped, so the caller must wipe its own buffer when it is done with it.
			 * @param key The secret key bytes, at least `minSecretKeyBytes` long.
			 * @return An empty value on success, or a `KeyError`. The keyring is unchanged on failure.
			 */
			static std::expected<void, KeyError> setSecretKey(std::span<const std::byte> key);

			/**
			 * @brief Sets the signing key from a file, which must be private to the owner.
			 * @details
			 * The file holds the raw key bytes. A symbolic link (POSIX `O_NOFOLLOW`, Windows
			 * `FILE_FLAG_OPEN_REPARSE_POINT`) is rejected. The checks are made on the open file, so it cannot be
			 * swapped between the check and the read. The file must be a regular file owned by the current user.
			 * On POSIX no permission bit may be set for the group or for others (for example `0600`). On Windows
			 * the access list may grant access only to the owner, to LocalSystem and to the Administrators group.
			 * The size must be at most 4096 bytes. The read buffer is wiped after the key is installed.
			 * @param path The key file.
			 * @return An empty value on success, or a `KeyError`: `FileError`, `InsecureFile`, `InvalidLength`,
			 * `Empty` or `TooShort`. The keyring is unchanged on failure.
			 * @note Implemented on POSIX systems and on Windows. Other platforms are not supported.
			 * @sa setSecretKey(std::span<const std::byte>)
			 */
			static std::expected<void, KeyError> setSecretKeyFromFile(const std::filesystem::path& path);

			/**
			 * @brief Tells whether a signing key is set.
			 * @return True if `setSecretKey()` has succeeded and `clearSecretKey()` has not been called since.
			 */
			static bool hasSecretKey();

			/**
			 * @brief Removes the signing key.
			 * @details
			 * After this call `create()` throws `std::logic_error`, and `validate()` and `getUser()` reject
			 * every token, until a new key is set. Calling it when no key is set has no effect.
			 * @post `hasSecretKey()` returns false.
			 */
			static void clearSecretKey() noexcept;

				/**
				 * @brief Sets the memory policy for the keys created from now on.
				 * @details
				 * `BestEffort` (the default) tries to lock the key pages and to exclude them from core dumps, and keeps the
				 * key when either step fails. `Require` makes such a failure reject the key with `KeyError::MemoryLockFailed`.
				 * Keys that already exist keep the protection they were created with.
				 * @param policy The policy for later keys.
				 * @note The lock is limited by `RLIMIT_MEMLOCK` for processes without `CAP_IPC_LOCK`. A `Require` key then
				 * fails on such a system. `MADV_DONTDUMP` is available on Linux only, so `Require` fails on other platforms.
				 * @sa keyMemoryPolicy(), isSigningKeyLocked()
				 */
				static void setKeyMemoryPolicy(KeyMemoryPolicy policy) noexcept;

				/**
				 * @brief Returns the memory policy for the keys created from now on.
				 * @return The current policy. The default is `KeyMemoryPolicy::BestEffort`.
				 */
				static KeyMemoryPolicy keyMemoryPolicy() noexcept;

				/**
				 * @brief Tells whether the memory of the current signing key is locked in RAM.
				 * @return True if a signing key is set and its pages were locked with `mlock` when it was created.
				 * False when no key is set, or when the lock was not possible under the policy in force at creation.
				 * @sa setKeyMemoryPolicy()
				 */
				static bool isSigningKeyLocked();

			/**
			 * @brief Adds a signing key with an id and makes it the key that signs new tokens.
			 * @details
			 * This is the rotation entry point. The new key is stored under @p kid, and `create()` writes that id
			 * in the `kid` header. The keys added before stay in the keyring, so tokens they signed still
			 * validate until they are removed with `removeSigningKey()`. The legacy key from `setSecretKey()`
			 * (empty id) also stays until it is removed.
			 *
			 * @param kid The key id, 1 to 256 bytes. It is public, so it must not be secret.
			 * @param key The secret key, at least `minSecretKeyBytes` bytes.
			 * @return An empty value on success, or the reason the id or key was rejected. The keyring is unchanged on failure.
			 * @post `hasSecretKey()` returns true, and `create()` signs with the key whose id is @p kid.
			 * @sa removeSigningKey(), setSecretKey(), generateSecretKey()
			 */
			static std::expected<void, KeyError> addSigningKey(std::string kid, std::string key);

			/**
			 * @brief Adds a signing key from bytes the caller already holds, with an id.
			 * @details Same rules as `addSigningKey(std::string, std::string)`. The caller's span is neither changed nor wiped.
			 * @param kid The key id, 1 to 256 bytes.
			 * @param key The secret key bytes, at least `minSecretKeyBytes` long.
			 * @return An empty value on success, or a `KeyError`.
			 */
			static std::expected<void, KeyError> addSigningKey(std::string kid, std::span<const std::byte> key);

			/**
			 * @brief Adds a signing key from a private key file, with an id.
			 * @details Same file rules as `setSecretKeyFromFile()`. The id is checked before the file is opened.
			 * @param kid The key id, 1 to 256 bytes.
			 * @param path The key file.
			 * @return An empty value on success, or a `KeyError`. The keyring is unchanged on failure.
			 */
			static std::expected<void, KeyError> addSigningKeyFromFile(std::string kid, const std::filesystem::path& path);

			/**
			 * @brief Removes the key with the given id from the keyring.
			 * @details
			 * Tokens signed with that key stop validating. If the key was the signing key, no key signs
			 * afterwards and `create()` throws until another key is added.
			 * @param kid The key id to remove. The empty id removes the legacy key.
			 * @return True if a key was removed, false if no key had that id.
			 */
			static bool removeSigningKey(const std::string& kid);

			/**
			 * @brief Generates a random key with the OpenSSL CSPRNG.
			 * @details Uses `RAND_bytes`. The random bytes are wiped from the temporary buffer after the copy into the result.
			 * @param bytes The key length, at least `minSecretKeyBytes`. The default is the minimum.
			 * @return The random key, or a `KeyError` (`TooShort` or `RandomFailure`).
			 * @note The result is a plain string owned by the caller. Pass it to `setSecretKey()` or `addSigningKey()`
			 * and then let it go out of scope.
			 */
			static std::expected<std::string, KeyError> generateSecretKey(std::size_t bytes = minSecretKeyBytes);

			/**
			 * @brief Derives a sub-key from a master secret with HKDF-SHA256 (RFC 5869).
			 * @details
			 * Use one derived key per purpose, for example one for tokens and one for another signature, so that
			 * a leak of one purpose does not reveal the others. The function is deterministic: the same inputs
			 * always give the same output.
			 * @param master The input keying material, not empty.
			 * @param salt An optional, public, random value. It may be empty.
			 * @param info A context label that binds the output to its purpose, for example `"tk4cpp-jwt-v1"`.
			 * @param length The number of bytes to derive, from 1 to 255 * 32.
			 * @return The derived bytes, or a `KeyError` (`Empty`, `InvalidLength` or `KdfFailure`).
			 * @sa addSigningKey()
			 */
			static std::expected<std::string, KeyError> deriveSecretKey(const std::string& master, const std::string& salt,
				const std::string& info, std::size_t length);

			/**
			 * @brief Sets the token duration.
			 * @details
			 * Sets the process-wide default lifetime that the two-argument overload of `create()` uses. The
			 * new value affects only tokens issued after the call. Tokens already issued keep the `exp`
			 * claim they were created with.
			 *
			 * The value is stored as whole seconds (`std::chrono::duration<int>`). It is not validated, so a
			 * zero or negative value is accepted. A zero value gives a token whose `exp` equals its `nbf`,
			 * which is already in the past when the token is validated. A negative value gives a token whose
			 * `exp` is before its `nbf` and which is never valid. The default lifetime is 24 hours.
			 *
			 * @param tokenDuration The duration for which the token is valid.
			 * @pre None. The function has no precondition in the code.
			 * @post Each later call to `create(const std::string&, const std::vector<std::string>&)` uses
			 * `tokenDuration` as its lifetime until this function is called again.
			 * @warning The write to the static member is not synchronised. Calling this function while
			 * another thread calls `create()` is a data race, which is undefined behaviour. Call it once at
			 * start-up, before other threads use the class.
			 * @sa create(), `TK4CPP::JWT::JWTHandler::m_tokenDuration`
			 */
			static void setTokenDuration(std::chrono::duration<int> tokenDuration);

			/**
			 * @brief Sets the issuer written to the `iss` claim by create().
			 * @details
			 * Process-wide, like setTokenDuration(). The initial value is `auth0`, the issuer the module wrote
			 * before this function existed, so tokens issued by an unchanged caller keep their claim.
			 * @param issuer The issuer. Must be non-empty and at most 256 characters long.
			 * @return `true` when the issuer was set. `false` when @p issuer is empty or too long; the previous
			 * value is kept in that case.
			 * @warning The write is not synchronised, like setTokenDuration(). Call it once at start-up, before
			 * other threads call create() or validate().
			 * @sa issuer(), validate(const std::string&, const std::string&)
			 */
			static bool setIssuer(std::string issuer);

			/**
			 * @brief Returns the issuer that create() writes to `iss`.
			 * @return The current issuer, `auth0` unless setIssuer() changed it.
			 */
			static std::string issuer();

			/**
			 * @brief Returns the `jti` (token identifier) of a token.
			 * @details
			 * The token is decoded but its signature is not checked. Call validate() first when the value is
			 * used for anything that must be trusted.
			 * @param token The JWT token.
			 * @return The identifier, or `std::nullopt` when the token is malformed or has no `jti` claim.
			 */
			static std::optional<std::string> tokenId(const std::string& token);

			/**
			 * @brief Returns the `iat` (issue time) of a token, in whole seconds since the Unix epoch.
			 * @details
			 * The token is decoded but its signature is not checked. Call validate() first when the value is
			 * used for anything that must be trusted.
			 * @param token The JWT token.
			 * @return The issue time, or `std::nullopt` when the token is malformed, has no `iat` claim, or
			 * the claim is not a number.
			 */
			static std::optional<std::chrono::seconds> issuedAt(const std::string& token);

			/**
			 * @brief Validates a JWT token.
			 * @details
			 * Equivalent to `validate(token, "", {})`. The signature, the `exp`, `nbf` and `iat` time
			 * claims when present, and the `HS256` algorithm are checked. The issuer and custom claims are not
			 * checked. See `validate(const std::string&, const std::string&, const std::map<std::string, std::string>&)`
			 * for the full sequence.
			 * @param token The JWT token to validate.
			 * @return True if the token is valid, false otherwise, including when no key is set.
			 * @note Any error, including an empty string, a malformed token or an unknown key id, results in `false`.
			 * The function does not throw for an invalid token. It rethrows `std::bad_alloc`, so that memory
			 * exhaustion is not reported as an invalid token.
			 * @sa validate(const std::string&, const std::string&, const std::map<std::string, std::string>&)
			 */
			static bool validate(const std::string& token);

			/**
			 * @brief Validates a JWT token with a specific issuer.
			 * @details
			 * Equivalent to `validate(token, issuer, {})`. In addition to the checks of the one-argument
			 * overload, the `iss` claim must be present and equal to `issuer`. An empty `issuer` disables the
			 * issuer check, so this overload then behaves like `validate(const std::string&)`.
			 * @param token The JWT token to validate.
			 * @param issuer The expected issuer of the token.
			 * @return True if the token is valid and the issuer matches, false otherwise.
			 * @note The issuer of a token created by `create()` is `auth0`.
			 * @sa validate(const std::string&, const std::string&, const std::map<std::string, std::string>&)
			 */
			static bool validate(const std::string& token, const std::string& issuer);

			/**
			 * @brief Validates a JWT token with specific claims.
			 * @details
			 * Equivalent to `validate(token, "", claims)`. Each entry of `claims` must be present in the
			 * payload as a JSON string equal to the entry value. An empty map adds no requirement. Only
			 * string-valued claims can match. A claim that is an array, such as `roles`, cannot match an entry
			 * of this map because the types differ.
			 * @param token The JWT token to validate.
			 * @param claims The expected claims in the token.
			 * @return True if the token is valid and the claims match, false otherwise.
			 * @note Claim names are case sensitive. The map is not ordered in a meaningful way, and the
			 * claims are checked in no defined order.
			 * @sa validate(const std::string&, const std::string&, const std::map<std::string, std::string>&)
			 */
			static bool validate(const std::string& token, const std::map<std::string, std::string>& claims);

			/**
			 * @brief Validates a JWT token with a specific issuer and claims.
			 * @details
			 * This is the complete validation entry point. The other overloads forward to it. The
			 * function checks, in this order of intent:
			 * 0. The key is selected by the token's `kid` header, or the legacy empty-id key when there is no
			 *    `kid`. If no key has that id, the token is rejected.
			 * 1. The token has three dot-separated base64url parts, and the header and payload are JSON.
			 * 2. The header `alg` is `HS256`. No other algorithm is accepted, so the `none` algorithm is
			 *    rejected.
			 * 3. The signature equals the HMAC-SHA256 of the first two parts, with the secret key.
			 * 4. The time claims present in the payload pass: `exp`, `iat` and `nbf`, with leeway 0.
			 * 5. If `issuer` is not empty, the `iss` claim equals `issuer`.
			 * 6. Each entry of `claims` matches a string claim of the payload.
			 *
			 * The checks in steps 4 to 6 are entries of one unordered set in the implementation. Their
			 * execution order is not defined, but the result is the same, because the function accepts only
			 * when every check passes.
			 *
			 * @par Validation decision tree
			 * The tree shows the logical conjunction of the checks. In the implementation, steps 4 to 6 are entries of one
			 * unordered set, so their execution order is not defined. The result is the same in every order.
			 * @dot
			 * digraph validate_tree {
			 *   rankdir=TB;
			 *   node [shape=box, fontname="Helvetica", fontsize=10];
			 *   edge [fontname="Helvetica", fontsize=9];
			 *   start [label="token, issuer, claims"];
			 *   key [label="secret key set ?"];
			 *   decode [label="decode parts 1 and 2\n(base64url, JSON)"];
			 *   alg [label="alg == HS256 ?"];
			 *   sig [label="HMAC-SHA256(key, parts 1 . 2)\n== signature ?"];
			 *   time [label="time claims present:\nnow <= exp, iat <= now, nbf <= now ?"];
			 *   iss [label="issuer empty, or iss == issuer ?"];
			 *   cl [label="every claim entry matches\na string claim ?"];
			 *   ok [label="return true", shape=ellipse];
			 *   ko [label="return false", shape=ellipse];
			 *   start -> key;
			 *   key -> ko [label="no"];
			 *   key -> decode [label="yes, inside try block"];
			 *   decode -> ko [label="exception"];
			 *   decode -> alg [label="parsed"];
			 *   alg -> ko [label="no"];
			 *   alg -> sig [label="yes"];
			 *   sig -> ko [label="no"];
			 *   sig -> time [label="yes"];
			 *   time -> ko [label="a check fails"];
			 *   time -> iss [label="all pass"];
			 *   iss -> ko [label="no"];
			 *   iss -> cl [label="yes"];
			 *   cl -> ko [label="no"];
			 *   cl -> ok [label="yes"];
			 * }
			 * @enddot
			 *
			 * @par Algorithm
			 * -# If no key is set, return `false`.
			 * -# Build a verifier with the default leeway of 0 and the default time checks for `exp`, `iat` and `nbf`.
			 * -# If `issuer` is not empty, add a check that the `iss` claim equals `issuer`.
			 * -# For each entry of `claims`, add a check that the payload has the claim as a string equal to the value.
			 * -# Allow only the `HS256` algorithm with the secret key.
			 * -# Inside a `try` block, decode the token. The decoder splits the token at the dots, decodes both base64url parts and parses the JSON. A malformed token raises an exception.
			 * -# Verify the decoded token. The verifier first checks that the header algorithm is allowed. It then recomputes the HMAC over the original base64url text of the first two parts and compares it with the decoded signature. Only after the signature passes, it runs the added checks.
			 * -# The time check of `exp` rejects the token when \f$ t_{now} > \mathit{exp} \f$. The check of `nbf` rejects it when `t_now < nbf`. The check of `iat` rejects it when `t_now < iat`. A check is skipped when its claim is absent.
			 * -# Return `true` if no exception was raised. Any exception, including a signature or claim failure, gives `false`.
			 *
			 * @par Complexity
			 * Time O(n + k), where `n` is the length of the token and `k` is the number of
			 * entries in `claims`. The cost is dominated by one HMAC-SHA256 pass over the signing input and one
			 * JSON parse of the payload. Memory is O(n) for the decoded parts.
			 *
			 * @param token The JWT token to validate.
			 * @param issuer The expected issuer of the token. An empty string disables the issuer check.
			 * @param claims The expected string claims in the token.
			 * @return True if the token is valid, the issuer matches, and the claims match, false otherwise.
			 * @pre The key with the token's id is set with `setSecretKey()` or `addSigningKey()`. Otherwise the function returns `false`.
			 * @note The signature is compared with `CRYPTO_memcmp` (OpenSSL), which takes the same time whatever the
			 * position of the first difference. The module does not use the jwt-cpp comparison, which is a plain loop.
			 * @note The time checks use the system clock, which is not monotonic. A clock change can make a
			 * fresh token invalid.
			 * @sa create(), getUser(), setSecretKey(), JWTHandler
			 */
			static bool validate(const std::string& token, const std::string& issuer, const std::map<std::string, std::string>& claims);

			/**
			 * @brief Retrieves the user from a JWT token.
			 * @details
			 * Validates the token with `validate(const std::string&)`. If the token is valid, the function
			 * decodes it a second time and returns the `user` payload claim. The issuer and the custom claims
			 * are not checked, so a valid token from any issuer that is signed with the same key yields its
			 * `user` claim.
			 *
			 * @par Algorithm
			 * -# Call `validate(token)`. If it returns `false`, return an empty string.
			 * -# Decode the token. Read the `user` payload claim and return it as a string.
			 *
			 * @par Complexity
			 * Time O(n), where `n` is the length of the token. The token is decoded twice, but the
			 * HMAC is computed once, inside `validate()`.
			 *
			 * @param token The JWT token.
			 * @return The username extracted from the token, or an empty string if the token is not valid.
			 * @throws std::out_of_range If the token is valid but has no `user` claim. The exception is
			 * raised by jwt-cpp (`claim not found`).
			 * @throws std::exception If the `user` claim is not a string. The exact type is raised by jwt-cpp.
			 * @warning An empty string is returned for an invalid token, and a valid token with an empty
			 * `user` also returns an empty string. The caller cannot tell these two cases apart from the return
			 * value, so call `validate(token)` first when that distinction matters.
			 * @warning The exception behaviour above is not documented by the function. A token that is valid
			 * for the module can therefore make this function throw, even though its contract is to return a
			 * string.
			 * @sa validate(const std::string&)
			 */
			static std::string getUser(const std::string& token);

		/*private:
			friend class AuthBase;*/
		public:
			/**
			 * @brief Creates a JWT token for a user with specific roles.
			 * @details
			 * Uses the process-wide default lifetime, which is 24 hours until `setTokenDuration()` changes it.
			 * The function is equivalent to `create(username, roles, m_tokenDuration)`.
			 * @param username The username for which the token is created.
			 * @param roles The roles assigned to the user.
			 * @return The created JWT token.
			 * @throws std::logic_error If no signing key is set. See `setSecretKey()`.
			 * @sa create(const std::string&, const std::vector<std::string>&, const std::chrono::duration<int>&), setTokenDuration()
			 */
			static std::string create(const std::string& username, const std::vector<std::string>& roles);

			/**
			 * @brief Creates a JWT token for a user with specific roles and token duration.
			 * @details
			 * Issues an `HS256` token whose claims are described in the class documentation. The issue time is
			 * taken from `std::chrono::system_clock` when the function is called and written to `iat`. The token
			 * carries a fresh random `jti`, is signed with the secret key set by `setSecretKey()`, and carries the
			 * issuer set by `setIssuer()` (`auth0` by default).
			 *
			 * @par Algorithm
			 * -# Read the secret key. If none is set, throw `std::logic_error`.
			 * -# Read the current time `t_now` from `std::chrono::system_clock`.
			 * -# Compute the expiry `exp = t_now + D`, where `D` is `tokenDuration`.
			 * -# Build the header with `typ` set to `JWS`. jwt-cpp adds `alg` set to `HS256`.
			 * -# Draw a 128-bit random `jti`. Set the payload claims `iat` and `nbf` to `t_now`, `exp` to `exp`, `jti` to that value, `iss` to the issuer set by `setIssuer()`, `user` to `username` and `roles` to a JSON array of `roles`.
			 * -# Serialize the header and payload to JSON, and base64url-encode each one without padding.
			 * -# Join the two encoded parts with a dot to form the signing input `S`.
			 * -# Compute `sigma = HMAC-SHA256_K(S)` with `K` the bytes of the secret key.
			 * -# Return `S || . || b64u(sigma)`.
			 *
			 * @par Creation pipeline
			 * @dot
			 * digraph create_pipeline {
			 *   rankdir=LR;
			 *   node [shape=box, fontname="Helvetica", fontsize=10];
			 *   edge [fontname="Helvetica", fontsize=9];
			 *   now [label="now = system_clock::now()"];
			 *   claims [label="payload claims:\nnbf, exp, iss, user, roles"];
			 *   hdr [label="header:\n{alg: HS256, typ: JWS}"];
			 *   b64h [label="base64url(header JSON)"];
			 *   b64p [label="base64url(payload JSON)"];
			 *   signin [label="S = part1 . part2"];
			 *   hmac [label="HMAC-SHA256, secret key"];
			 *   b64s [label="base64url(signature)"];
			 *   tok [label="token = S . signature", shape=ellipse];
			 *   now -> claims [label="exp = now + D, nbf = now"];
			 *   claims -> b64p [label="serialise JSON"];
			 *   hdr -> b64h [label="serialise JSON"];
			 *   b64h -> signin [label="join with ."];
			 *   b64p -> signin [label="join with ."];
			 *   signin -> hmac [label="message"];
			 *   hmac -> b64s [label="32-byte digest"];
			 *   signin -> tok [label="prefix"];
			 *   b64s -> tok [label="append after ."];
			 * }
			 * @enddot
			 *
			 * @par Complexity
			 * Time O(n + R), where `n` is the length of the token and `R` is the total length
			 * of the role strings. Memory is O(n).
			 *
			 * @param username The username for which the token is created. It is stored as is, without
			 * validation, and an empty username is accepted.
			 * @param roles The roles assigned to the user. They are stored in the given order, and an empty
			 * list gives an empty `roles` array.
			 * @param tokenDuration The duration for which the token is valid, in whole seconds. A zero or
			 * negative duration is accepted and gives a token that is not valid. See `setTokenDuration()`.
			 * @return The created JWT token.
			 * @throws std::logic_error If no signing key is set. The function never signs with a default key.
			 * @post The returned token is signed with the secret key, with the header `{"alg":"HS256","typ":"JWS"}`,
			 * and with `exp - nbf = D`.
			 * @throws std::runtime_error If the random source cannot produce the `jti` value.
			 * @throws std::bad_alloc If memory for the token cannot be allocated. The function does not catch it.
			 * @sa validate(), setSecretKey(), setTokenDuration(), setIssuer(), tokenId(), issuedAt()
			 */
			static std::string create(const std::string& username, const std::vector<std::string>& roles, const std::chrono::duration<int>& tokenDuration);

		private:
			/**
			 * @brief The duration for which the token is valid.
			 * @details
			 * Process-wide default lifetime in whole seconds. It is used by the two-argument overload of
			 * `create()`. It is initialised to 24 hours in `src/JWTHandler.cpp` and written by
			 * `setTokenDuration()`. `validate()` does not read it.
			 * @warning The member is not synchronised. See `setTokenDuration()`.
			 */
			static std::chrono::duration<int> m_tokenDuration;

			/**
			 * @brief The value written to `iss` by create().
			 * @details
			 * Initialised to `auth0` in `src/JWTHandler.cpp` and written by `setIssuer()`. `validate()` does
			 * not read it; the caller passes the expected issuer to it.
			 * @warning The member is not synchronised. See `setIssuer()`.
			 */
			static std::string m_issuer;
		};
	}
}
