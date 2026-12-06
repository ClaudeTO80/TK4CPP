/**
 * @file JWTHandler.cpp
 * @brief Implementation of TK4CPP::JWT::JWTHandler on top of jwt-cpp.
 * @details
 * This file implements the functions declared in `TK4CPP/JWT/JWTHandler.h`. Tokens are built with the
 * jwt-cpp builder and checked with the jwt-cpp verifier. Only the `HS256` algorithm is used, with the key
 * `"HiAll"`. The key and the issuer `auth0` are literals in this file, so they belong to the implementation
 * and not to the interface.
 *
 * The public contract, the claim layout and the algorithm steps are documented in the header. The
 * comments in this file describe what each definition does in the code.
 * @warning The HMAC key `"HiAll"` is a hardcoded literal in this file. It appears twice: when a token is
 * signed in `create()` and when a token is verified in `validate()`. Anyone who can read this source or the
 * compiled module can forge tokens that this module accepts. Replace the literal with an injected key before
 * any real use, and never put a production secret in source code. See CLAUDE.md, "Known problems", item 6.
 * @todo Make the key injectable. `JWTHandler` has no key setter, so both literals must change together.
 */

#include "TK4CPP/JWT/JWTHandler.h"

#include <algorithm>

#include "jwt-cpp/jwt.h"

using namespace TK4CPP;
using namespace TK4CPP::JWT;

 // Implementation:
 // Definition of the process-wide default lifetime. It is 24 hours, from `std::chrono::hours(24)`, converted
 // to whole seconds by the implicit conversion to `std::chrono::duration<int>`.
 // Warning: The member is written by `setTokenDuration()` without synchronisation.
std::chrono::duration<int> JWTHandler::m_tokenDuration{ std::chrono::hours(24) };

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
 // Implementation: `now` and `expireTime` are `std::chrono::system_clock` time points. The jwt-cpp builder sets
 // the header type to `JWS`, the not-before claim to `now`, the expiry claim to `expireTime`, the issuer to
 // `auth0`, the `user` claim to `username` and the `roles` claim to a JSON array. `sign()` uses the HS256
 // algorithm with the key `"HiAll"`. The builder converts the time points to whole seconds.
 // Warning: The issuer and the key are literals. See the file-level warning.
std::string JWTHandler::create(const std::string& username, const std::vector<std::string>& roles, const std::chrono::duration<int>& tokenDuration)
{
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
				/// @warning The HMAC key "HiAll" is a hardcoded literal (see the file-level warning). Tokens are signed with it here.
				.sign(jwt::algorithm::hs256{ "HiAll" });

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
 // Implementation: the verifier is built first, outside the `try` block, so `std::bad_alloc` can escape from
 // this function. A non-empty issuer is added with `with_issuer()`, and each entry of `claims` is added with
 // `with_claim()` as a string-equality check. The allowed algorithm is then set to HS256 with the key
 // `"HiAll"`. The token is decoded and verified inside the `try` block. Any `std::exception` raised there
 // produces `false`. The listed jwt-cpp catch clauses also produce `false`; they are kept as documentation of
 // the error types that can occur.
 // Note: The loop over `claims` copies each entry before adding it, so its cost is linear in the number of
 // entries.
 // Warning: The key `"HiAll"` below is the only key accepted, and it must match the key used in `create()`.
bool JWTHandler::validate(const std::string& token, const std::string& issuer, const std::map<std::string,std::string>& claims)
{
	auto verifier = jwt::verify();

	if (!issuer.empty())
		verifier = verifier.with_issuer(issuer);

	std::for_each(claims.begin(), claims.end(), [&](std::pair<std::string,std::string> curr) {
		verifier = verifier.with_claim(curr.first, jwt::claim(std::string(curr.second)));
		});

	/// @warning The HMAC key "HiAll" is a hardcoded literal (see the file-level warning). Tokens are verified with it here.
	verifier= verifier.allow_algorithm(jwt::algorithm::hs256{ "HiAll" });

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

