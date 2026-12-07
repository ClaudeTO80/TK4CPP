/**
 * @file JWTHandler.cpp
 * @brief Implementation of TK4CPP::JWT::JWTHandler on top of jwt-cpp.
 * @details
 * This file implements the functions declared in `TK4CPP/JWT/JWTHandler.h`. Tokens are built with the
 * jwt-cpp builder and checked with the jwt-cpp verifier. Only the `HS256` algorithm is used.
 *
 * The signing key is not a literal in this file. It is injected at run time with
 * `JWTHandler::setSecretKey()`, stored in the anonymous namespace below and read through
 * `currentKey()`, which takes the mutex. Every signing and verifying path goes through `currentKey()`,
 * so there is a single source of the key and no default key.
 *
 * The public contract, the claim layout and the algorithm steps are documented in the header. The
 * comments in this file describe what each definition does in the code.
 */

#include "TK4CPP/JWT/JWTHandler.h"

#include <algorithm>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <utility>

#include "jwt-cpp/jwt.h"

using namespace TK4CPP;
using namespace TK4CPP::JWT;

namespace
{
	/**
	 * @brief Guards `g_secretKey`.
	 * @details Every read and every write of the key takes this mutex, so a key change from one thread is
	 * seen by the next call on another thread.
	 */
	std::mutex g_keyMutex;

	/**
	 * @brief The process-wide HMAC key, or an empty optional when no key has been set.
	 * @details Written by `JWTHandler::setSecretKey()` and `JWTHandler::clearSecretKey()`, read by
	 * `currentKey()`. It is never initialised to a default value.
	 */
	std::optional<std::string> g_secretKey;

	/**
	 * @brief Returns a copy of the current signing key.
	 * @details Takes `g_keyMutex` for the duration of the copy and returns it by value, so the caller
	 * signs or verifies with a stable key even if another thread replaces it afterwards.
	 * @return The key, or an empty optional if no key is set.
	 */
	std::optional<std::string> currentKey()
	{
		std::lock_guard<std::mutex> lock(g_keyMutex);
		return g_secretKey;
	}
}

 // Implementation:
 // Definition of the process-wide default lifetime. It is 24 hours, from `std::chrono::hours(24)`, converted
 // to whole seconds by the implicit conversion to `std::chrono::duration<int>`.
 // Warning: The member is written by `setTokenDuration()` without synchronisation.
std::chrono::duration<int> JWTHandler::m_tokenDuration{ std::chrono::hours(24) };

 // Implementation:
 // Checks the length, then stores the key under `g_keyMutex`. A rejected key leaves the previous key in
 // place. The key is moved into the module, so no extra copy is kept by this function.
std::expected<void, KeyError> JWTHandler::setSecretKey(std::string key)
{
	if (key.empty())
		return std::unexpected(KeyError::Empty);

	if (key.size() < minSecretKeyBytes)
		return std::unexpected(KeyError::TooShort);

	std::lock_guard<std::mutex> lock(g_keyMutex);
	g_secretKey = std::move(key);
	return {};
}

 // Implementation:
 // Returns true when `currentKey()` holds a value. The check and the value are not read atomically with a
 // later call, so the answer can be stale as soon as it is returned.
bool JWTHandler::hasSecretKey()
{
	return currentKey().has_value();
}

 // Implementation:
 // Resets `g_secretKey` to an empty optional under `g_keyMutex`. Calling it without a key is a no-op.
 // The key bytes are released, but they are not overwritten first.
void JWTHandler::clearSecretKey() noexcept
{
	std::lock_guard<std::mutex> lock(g_keyMutex);
	g_secretKey.reset();
}

 // Implementation:
 // Stores the value in `m_tokenDuration` and performs no validation. The write is neither atomic nor guarded
 // by a mutex.
 // Warning: Calling this function while another thread calls `create(const std::string&, const std::vector<std::string>&)`
 // is a data race, which is undefined behaviour.
void JWTHandler::setTokenDuration(std::chrono::duration<int>  tokenDuration)
{
	m_tokenDuration = tokenDuration;
}

 // Implementation:
 // Forwards to the three-argument overload with the current value of `m_tokenDuration`. The value is read at
 // call time, so a change made by `setTokenDuration()` before the call takes effect.
std::string JWTHandler::create(const std::string& username, const std::vector<std::string>& roles)
{
	return create(username, roles, m_tokenDuration);
}

 // Implementation:
 // Reads the key first and throws `std::logic_error` when none is set, so a token is never signed with a
 // default key. `now` and `expireTime` are `std::chrono::system_clock` time points. The jwt-cpp builder sets
 // the header type to `JWS`, the not-before claim to `now`, the expiry claim to `expireTime`, the issuer to
 // `auth0`, the `user` claim to `username` and the `roles` claim to a JSON array. `sign()` uses the HS256
 // algorithm with the key read above. The builder converts the time points to whole seconds.
 // Warning: The issuer `auth0` is a literal. The key is never written to the token except as the MAC.
std::string JWTHandler::create(const std::string& username, const std::vector<std::string>& roles, const std::chrono::duration<int>& tokenDuration)
{
	const std::optional<std::string> key = currentKey();
	if (!key)
		throw std::logic_error("TK4CPP::JWT: no secret key set; call JWTHandler::setSecretKey() before create()");

	const std::chrono::time_point<std::chrono::system_clock> now = std::chrono::system_clock::now();
	const std::chrono::time_point<std::chrono::system_clock> expireTime = now + tokenDuration;

	jwt::traits::kazuho_picojson::string_type token =
			jwt::create()
				.set_type("JWS")
				.set_not_before(now)
				.set_expires_at(expireTime)
				.set_issuer("auth0")
				.set_payload_claim("user", jwt::claim(username))
				.set_payload_claim("roles", jwt::claim(roles.begin(),roles.end()))
				.sign(jwt::algorithm::hs256{ *key });

	return token;
}

 // Implementation:
 // Forwards to the three-argument overload with an empty issuer and an empty claim map, so only the signature
 // and the time claims are checked.
bool JWTHandler::validate(const std::string& token)
{
	return validate(token, "", {});
}

 // Implementation:
 // Forwards to the three-argument overload with an empty claim map. The issuer check is performed there.
bool JWTHandler::validate(const std::string& token, const std::string& issuer)
{
	return validate(token, issuer, {});
}

 // Implementation:
 // Forwards to the three-argument overload with an empty issuer, which disables the issuer check there.
bool JWTHandler::validate(const std::string& token, const std::map<std::string, std::string>& claims)
{
	return validate(token, "", claims);
}

 // Implementation:
 // Reads the key first and returns `false` when none is set, so no token is accepted without a key. The
 // verifier is then built, outside the `try` block, so `std::bad_alloc` can escape from this function. A
 // non-empty issuer is added with `with_issuer()`, and each entry of `claims` is added with `with_claim()` as
 // a string-equality check. The allowed algorithm is then set to HS256 with the key read above. The token is
 // decoded and verified inside the `try` block. Any `std::exception` raised there produces `false`. The
 // listed jwt-cpp catch clauses also produce `false`; they are kept as documentation of the error types that
 // can occur.
 // Note: The loop over `claims` copies each entry before adding it, so its cost is linear in the number of
 // entries.
bool JWTHandler::validate(const std::string& token, const std::string& issuer, const std::map<std::string,std::string>& claims)
{
	const std::optional<std::string> key = currentKey();
	if (!key)
		return false;

	auto verifier = jwt::verify();

	if (!issuer.empty())
		verifier = verifier.with_issuer(issuer);

	std::for_each(claims.begin(), claims.end(), [&](std::pair<std::string,std::string> curr) {
		verifier = verifier.with_claim(curr.first, jwt::claim(std::string(curr.second)));
		});

	verifier = verifier.allow_algorithm(jwt::algorithm::hs256{ *key });

	try
	{
		verifier.verify(jwt::decode(token));
		return true;
	}

	catch (const jwt::error::rsa_exception& ) {}
	catch (const jwt::error::ecdsa_exception& ) {}
	catch (const jwt::error::signature_verification_exception& ) {}
	catch (const jwt::error::signature_generation_exception& ) {}
	catch (const jwt::error::token_verification_exception& ) {}
	catch (const std::exception& ) {}

	return false;
}

 // Implementation:
 // Implementation: `validate(token)` runs first. The `user` claim is read from a second decode of the same
 // token. `get_payload_claim()` throws `jwt::error::claim_not_present_exception`, which derives from
 // `std::out_of_range`, when the claim is absent. `as_string()` raises an exception from jwt-cpp when the
 // claim is not a string. Neither exception is caught in this function.
 // Warning: These exceptions can reach the caller, although the header documents `getUser()` as returning a
 // string for a valid token.
std::string JWTHandler::getUser(const std::string& token)
{
	static std::string empty("");
	return		validate(token)
			?	jwt::decode(token).get_payload_claim("user").as_string()
			:	empty;

}
