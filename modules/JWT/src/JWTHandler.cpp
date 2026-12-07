/**
 * @file JWTHandler.cpp
 * @brief Implementation of TK4CPP::JWT::JWTHandler on top of jwt-cpp and OpenSSL 3.
 * @details
 * This file implements the functions declared in `TK4CPP/JWT/JWTHandler.h`. Tokens are built with the
 * jwt-cpp builder and checked with the jwt-cpp verifier. Only the `HS256` algorithm is used.
 *
 * Three OpenSSL facilities are used here, all in this file and none in the public header:
 * - `EVP_MAC` (HMAC-SHA256) computes the signature, through the custom algorithm `Hs256ConstantTime`.
 * - `CRYPTO_memcmp` compares the signature in constant time. The jwt-cpp comparison is a plain loop.
 * - `OPENSSL_cleanse` wipes key bytes when a key is replaced or cleared. `RAND_bytes` generates keys and
 *   `EVP_KDF` (HKDF) derives sub-keys.
 *
 * Keys are kept in a keyring keyed by key id (`kid`). The key id `""` is the legacy key set by
 * `setSecretKey()`: tokens made with it carry no `kid` header. Each key is a `SecretKey` owned through a
 * `std::shared_ptr`, so the copies that jwt-cpp makes of the algorithm object share one buffer, and that
 * buffer is wiped once when the last copy is destroyed.
 *
 * Key bytes enter the module through `std::span`, so the caller does not need a `std::string` copy. A key
 * file is read straight into a buffer that is wiped after the key is installed. On POSIX systems the file
 * is opened with `O_NOFOLLOW` and must be owned by the effective user with no group or other permissions.
 *
 * The public contract, the claim layout and the algorithm steps are documented in the header.
 */

#include "TK4CPP/JWT/JWTHandler.h"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/params.h>
#include <openssl/rand.h>

#include "jwt-cpp/jwt.h"

using namespace TK4CPP;
using namespace TK4CPP::JWT;

namespace
{
	/// Largest key file accepted by the file loaders, in bytes.
	constexpr std::uintmax_t kMaxKeyFileBytes = 4096;

	/**
	 * @class SecretKey
	 * @brief Owns the bytes of one HMAC key and wipes them when it is destroyed.
	 * @details
	 * The bytes are copied from the source, and a source string is wiped at once, so the key exists in one
	 * buffer only. The class is not copyable. Copies of the key are made by sharing `SecretKeyPtr`.
	 */
	class SecretKey final
	{
	public:
		/**
		 * @brief Copies the bytes of @p source and wipes @p source.
		 * @param source The key text. It is empty after this call.
		 */
		explicit SecretKey(std::string& source)
			: m_bytes(source.begin(), source.end())
		{
			OPENSSL_cleanse(source.data(), source.size());
			source.clear();
		}

		/**
		 * @brief Copies the bytes of @p source. The source is owned by the caller and is not changed.
		 * @param source The key bytes.
		 */
		explicit SecretKey(std::span<const std::byte> source)
			: m_bytes(reinterpret_cast<const unsigned char*>(source.data()),
				reinterpret_cast<const unsigned char*>(source.data()) + source.size())
		{
		}

		SecretKey(const SecretKey&) = delete;
		SecretKey& operator=(const SecretKey&) = delete;

		/// @brief Wipes the key bytes with `OPENSSL_cleanse`, which the compiler may not remove.
		~SecretKey()
		{
			OPENSSL_cleanse(m_bytes.data(), m_bytes.size());
		}

		/// @return Pointer to the first key byte.
		const unsigned char* data() const noexcept { return m_bytes.data(); }

		/// @return Number of key bytes.
		std::size_t size() const noexcept { return m_bytes.size(); }

	private:
		/// Key bytes. Wiped in the destructor.
		std::vector<unsigned char> m_bytes;
	};

	/// Shared, immutable ownership of one key. Copies of an algorithm object share it.
	using SecretKeyPtr = std::shared_ptr<const SecretKey>;

	/**
	 * @class Hs256ConstantTime
	 * @brief HS256 algorithm for jwt-cpp: HMAC-SHA256 from OpenSSL, constant-time signature comparison.
	 * @details
	 * jwt-cpp provides `jwt::algorithm::hs256`, whose `verify()` compares bytes in a loop. This class
	 * keeps the same name and signing input, so tokens are identical, but it compares with `CRYPTO_memcmp`.
	 * The key is held through `SecretKeyPtr`, which is required because jwt-cpp copies the algorithm object.
	 */
	class Hs256ConstantTime final
	{
	public:
		/// @param key The key used for signing and verifying. Must not be null.
		explicit Hs256ConstantTime(SecretKeyPtr key)
			: m_key(std::move(key))
		{
		}

		/// @return The JWS algorithm name written to the `alg` header, `"HS256"`.
		std::string name() const { return "HS256"; }

		/**
		 * @brief Computes HMAC-SHA256 over @p data with the key.
		 * @param data The signing input, `base64url(header) . base64url(payload)`.
		 * @param ec Set to `hmac_failed` if any OpenSSL call fails.
		 * @return The 32-byte MAC, or an empty string on failure.
		 */
		std::string sign(const std::string& data, std::error_code& ec) const
		{
			ec.clear();

			std::unique_ptr<EVP_MAC, decltype(&EVP_MAC_free)> mac(EVP_MAC_fetch(nullptr, "HMAC", nullptr), EVP_MAC_free);
			std::unique_ptr<EVP_MAC_CTX, decltype(&EVP_MAC_CTX_free)> ctx(
				mac ? EVP_MAC_CTX_new(mac.get()) : nullptr, EVP_MAC_CTX_free);
			if (!ctx)
			{
				ec = jwt::error::signature_generation_error::hmac_failed;
				return {};
			}

			std::string digest = "SHA256";
			OSSL_PARAM params[] = {
				OSSL_PARAM_construct_utf8_string(OSSL_MAC_PARAM_DIGEST, digest.data(), digest.size()),
				OSSL_PARAM_construct_end()
			};

			if (EVP_MAC_init(ctx.get(), m_key->data(), m_key->size(), params) != 1
				|| EVP_MAC_update(ctx.get(), reinterpret_cast<const unsigned char*>(data.data()), data.size()) != 1)
			{
				ec = jwt::error::signature_generation_error::hmac_failed;
				return {};
			}

			std::string out(EVP_MAX_MD_SIZE, '\0');
			std::size_t outLen = 0;
			if (EVP_MAC_final(ctx.get(), reinterpret_cast<unsigned char*>(out.data()), &outLen, out.size()) != 1)
			{
				ec = jwt::error::signature_generation_error::hmac_failed;
				return {};
			}
			out.resize(outLen);
			return out;
		}

		/**
		 * @brief Checks @p signature against the MAC of @p data in constant time.
		 * @param data The signing input.
		 * @param signature The signature from the token, raw bytes.
		 * @param ec Set to `invalid_signature` when the signature does not match, or to a generation error.
		 * @note The lengths are compared first. A length difference is not secret, since the MAC length is
		 * fixed for HS256. The bytes are then compared with `CRYPTO_memcmp`, which does not stop at the
		 * first difference.
		 */
		void verify(const std::string& data, const std::string& signature, std::error_code& ec) const
		{
			const std::string expected = sign(data, ec);
			if (ec)
				return;

			if (expected.size() != signature.size()
				|| CRYPTO_memcmp(expected.data(), signature.data(), expected.size()) != 0)
			{
				ec = jwt::error::signature_verification_error::invalid_signature;
			}
		}

	private:
		/// Key shared with the other copies of this object.
		SecretKeyPtr m_key;
	};

	/**
	 * @brief The process-wide keyring and the id of the key used for signing.
	 * @details Guarded by `g_keyMutex`. `currentKid` is empty when no key is set, so `hasSecretKey()` is
	 * false, and the empty key id itself names the legacy key. Its signed tokens carry no `kid` header.
	 */
	struct Keyring
	{
		/// Keys by id. The empty id is the legacy key from `setSecretKey()`.
		std::map<std::string, SecretKeyPtr> keys;
		/// Id of the key that signs new tokens, or empty optional when no key is set.
		std::optional<std::string> currentKid;
	};

	/// Guards `g_keyring`. Every read and write takes it.
	std::mutex g_keyMutex;

	/// The keyring. Never initialised to a default key.
	Keyring g_keyring;

	/**
	 * @brief Returns the key and id that sign new tokens.
	 * @param kidOut Receives the id of the current key. Unchanged when no key is set.
	 * @return The current key, or null when no key is set.
	 */
	SecretKeyPtr currentSigningKey(std::string& kidOut)
	{
		std::lock_guard<std::mutex> lock(g_keyMutex);
		if (!g_keyring.currentKid)
			return nullptr;

		kidOut = *g_keyring.currentKid;
		return g_keyring.keys.at(kidOut);
	}

	/**
	 * @brief Returns the key with the given id.
	 * @param kid The key id from the token header, or empty for a token with no `kid` header.
	 * @return The key, or null when no key has that id.
	 */
	SecretKeyPtr findKey(const std::string& kid)
	{
		std::lock_guard<std::mutex> lock(g_keyMutex);
		const auto it = g_keyring.keys.find(kid);
		return it == g_keyring.keys.end() ? nullptr : it->second;
	}

	/**
	 * @brief Checks the length of a signing key.
	 * @param size The number of key bytes.
	 * @return An empty value when the key is acceptable, or the reason it is rejected.
	 */
	std::expected<void, KeyError> checkKeyBytes(std::size_t size)
	{
		if (size == 0)
			return std::unexpected(KeyError::Empty);
		if (size < JWTHandler::minSecretKeyBytes)
			return std::unexpected(KeyError::TooShort);
		return {};
	}

	/**
	 * @brief Makes @p key the only key in the keyring, under the legacy empty id, and signing.
	 * @param key The key to install. It is shared with the keyring.
	 */
	void installLegacyKey(SecretKeyPtr key)
	{
		std::lock_guard<std::mutex> lock(g_keyMutex);
		g_keyring.keys.clear();
		g_keyring.keys.emplace(std::string{}, std::move(key));
		g_keyring.currentKid = std::string{};
	}

	/**
	 * @brief Stores @p key under @p kid and makes it the signing key. Other keys stay in the keyring.
	 * @param kid The key id, already checked by the caller.
	 * @param key The key to install.
	 */
	void installSigningKey(std::string kid, SecretKeyPtr key)
	{
		std::lock_guard<std::mutex> lock(g_keyMutex);
		g_keyring.keys[kid] = std::move(key);
		g_keyring.currentKid = std::move(kid);
	}

	/**
	 * @brief Views a byte vector as a span of `std::byte`.
	 * @param bytes The vector to view. It must outlive the span.
	 * @return A span over the same bytes.
	 */
	std::span<const std::byte> asBytes(const std::vector<unsigned char>& bytes) noexcept
	{
		return { reinterpret_cast<const std::byte*>(bytes.data()), bytes.size() };
	}

#if defined(__unix__) || defined(__APPLE__)
	/// Closes a file descriptor when it goes out of scope.
	class FdCloser final
	{
	public:
		explicit FdCloser(int fd) noexcept : m_fd(fd) {}
		FdCloser(const FdCloser&) = delete;
		FdCloser& operator=(const FdCloser&) = delete;
		~FdCloser() { ::close(m_fd); }
	private:
		int m_fd;
	};

	/**
	 * @brief Reads a key file into a new buffer, enforcing the owner and permission rules.
	 * @details
	 * The file is opened with `O_NOFOLLOW`, so a symbolic link is rejected, and the checks are made on the
	 * open descriptor, so the file cannot be swapped between the check and the read. The file must be a
	 * regular file owned by the effective user, with no permission bits for the group or for others.
	 * @param path The key file.
	 * @return The file bytes, or a `KeyError`: `FileError` for open, stat or read failures, `InsecureFile` for
	 * the owner or permission rules, `InvalidLength` for a file above `kMaxKeyFileBytes`.
	 * @note On a read failure the partial buffer is wiped before the error is returned.
	 */
	std::expected<std::vector<unsigned char>, KeyError> readKeyFile(const std::filesystem::path& path)
	{
		const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
		if (fd < 0)
			return std::unexpected(KeyError::FileError);
		FdCloser closer(fd);

		struct stat st {};
		if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode))
			return std::unexpected(KeyError::FileError);
		if (st.st_uid != ::geteuid() || (st.st_mode & (S_IRWXG | S_IRWXO)) != 0)
			return std::unexpected(KeyError::InsecureFile);
		if (st.st_size < 0 || static_cast<std::uintmax_t>(st.st_size) > kMaxKeyFileBytes)
			return std::unexpected(KeyError::InvalidLength);

		std::vector<unsigned char> bytes(static_cast<std::size_t>(st.st_size));
		std::size_t done = 0;
		while (done < bytes.size())
		{
			const ssize_t n = ::read(fd, bytes.data() + done, bytes.size() - done);
			if (n < 0 && errno == EINTR)
				continue;
			if (n <= 0)
			{
				OPENSSL_cleanse(bytes.data(), bytes.size());
				return std::unexpected(KeyError::FileError);
			}
			done += static_cast<std::size_t>(n);
		}
		return bytes;
	}
#else
	/**
	 * @brief Key files are not supported on this platform.
	 * @return Always `KeyError::Unsupported`. The file checks are POSIX-specific and are not implemented here.
	 */
	std::expected<std::vector<unsigned char>, KeyError> readKeyFile(const std::filesystem::path&)
	{
		return std::unexpected(KeyError::Unsupported);
	}
#endif
}

 // Implementation:
 // Definition of the process-wide default lifetime. It is 24 hours, from `std::chrono::hours(24)`, converted
 // to whole seconds by the implicit conversion to `std::chrono::duration<int>`.
 // Warning: The member is written by `setTokenDuration()` without synchronisation.
std::chrono::duration<int> JWTHandler::m_tokenDuration{ std::chrono::hours(24) };

 // Implementation:
 // Checks the length, then copies the key into a `SecretKey`, which wipes the source string. The keyring is
 // replaced with the legacy key. A rejected key leaves the keyring unchanged.
std::expected<void, KeyError> JWTHandler::setSecretKey(std::string key)
{
	if (auto check = checkKeyBytes(key.size()); !check)
		return check;

	installLegacyKey(std::make_shared<SecretKey>(key));
	return {};
}

 // Implementation:
 // Checks the length, then copies the bytes into a `SecretKey`. The caller's span is not changed or wiped.
 // The keyring is replaced with the legacy key.
std::expected<void, KeyError> JWTHandler::setSecretKey(std::span<const std::byte> key)
{
	if (auto check = checkKeyBytes(key.size()); !check)
		return check;

	installLegacyKey(std::make_shared<SecretKey>(key));
	return {};
}

 // Implementation:
 // Reads the file into a buffer, installs the key from the buffer, and wipes the buffer on every path. The
 // file contents are the raw key bytes, with no encoding and no trailing newline stripped.
std::expected<void, KeyError> JWTHandler::setSecretKeyFromFile(const std::filesystem::path& path)
{
	auto bytes = readKeyFile(path);
	if (!bytes)
		return std::unexpected(bytes.error());

	auto result = setSecretKey(asBytes(*bytes));
	OPENSSL_cleanse(bytes->data(), bytes->size());
	return result;
}

 // Implementation:
 // Checks the id and the key, then stores the key under the id and makes it the signing key. Keys with other
 // ids stay in the keyring, so tokens they signed still verify until `removeSigningKey()`.
std::expected<void, KeyError> JWTHandler::addSigningKey(std::string kid, std::string key)
{
	if (kid.empty() || kid.size() > 256)
		return std::unexpected(KeyError::InvalidKeyId);
	if (auto check = checkKeyBytes(key.size()); !check)
		return check;

	installSigningKey(std::move(kid), std::make_shared<SecretKey>(key));
	return {};
}

 // Implementation:
 // The same checks as the string overload, applied to the span. The span is copied, not wiped.
std::expected<void, KeyError> JWTHandler::addSigningKey(std::string kid, std::span<const std::byte> key)
{
	if (kid.empty() || kid.size() > 256)
		return std::unexpected(KeyError::InvalidKeyId);
	if (auto check = checkKeyBytes(key.size()); !check)
		return check;

	installSigningKey(std::move(kid), std::make_shared<SecretKey>(key));
	return {};
}

 // Implementation:
 // Reads the key file, then adds the key through the span overload. The file buffer is wiped after the key
 // is installed. An invalid id is rejected before the file is opened.
std::expected<void, KeyError> JWTHandler::addSigningKeyFromFile(std::string kid, const std::filesystem::path& path)
{
	if (kid.empty() || kid.size() > 256)
		return std::unexpected(KeyError::InvalidKeyId);

	auto bytes = readKeyFile(path);
	if (!bytes)
		return std::unexpected(bytes.error());

	auto result = addSigningKey(std::move(kid), asBytes(*bytes));
	OPENSSL_cleanse(bytes->data(), bytes->size());
	return result;
}

 // Implementation:
 // Erases the key with the given id under `g_keyMutex`. When that key was the signing key, no key is
 // signing afterwards, so `create()` throws until another key is set. The erased key is wiped when its last
 // shared owner is destroyed.
bool JWTHandler::removeSigningKey(const std::string& kid)
{
	std::lock_guard<std::mutex> lock(g_keyMutex);
	if (g_keyring.keys.erase(kid) == 0)
		return false;

	if (g_keyring.currentKid && *g_keyring.currentKid == kid)
		g_keyring.currentKid.reset();
	return true;
}

 // Implementation:
 // Empties the keyring and the signing key id under `g_keyMutex`. The key objects are wiped when their
 // last owner releases them, which may be later if a copy of an algorithm object still exists.
void JWTHandler::clearSecretKey() noexcept
{
	std::lock_guard<std::mutex> lock(g_keyMutex);
	g_keyring.keys.clear();
	g_keyring.currentKid.reset();
}

 // Implementation:
 // True when a signing key is set. The answer can be stale as soon as it is returned.
bool JWTHandler::hasSecretKey()
{
	std::lock_guard<std::mutex> lock(g_keyMutex);
	return g_keyring.currentKid.has_value();
}

 // Implementation:
 // Fills a local buffer with `RAND_bytes`, copies it into the result and wipes the buffer. The buffer is
 // wiped on every path after it is filled.
std::expected<std::string, KeyError> JWTHandler::generateSecretKey(std::size_t bytes)
{
	if (bytes < minSecretKeyBytes)
		return std::unexpected(KeyError::TooShort);

	std::vector<unsigned char> buffer(bytes);
	const bool ok = RAND_bytes(buffer.data(), static_cast<int>(buffer.size())) == 1;
	std::string key;
	if (ok)
		key.assign(buffer.begin(), buffer.end());
	OPENSSL_cleanse(buffer.data(), buffer.size());

	if (!ok)
		return std::unexpected(KeyError::RandomFailure);
	return key;
}

 // Implementation:
 // HKDF (RFC 5869) with SHA-256 through `EVP_KDF`: extract with @p salt, expand with @p info to @p length
 // bytes. The fetched KDF and the context are freed by their unique pointers on every path. The derived
 // bytes are returned as a string, which the caller owns.
std::expected<std::string, KeyError> JWTHandler::deriveSecretKey(const std::string& master, const std::string& salt,
	const std::string& info, std::size_t length)
{
	if (master.empty())
		return std::unexpected(KeyError::Empty);
	// HKDF output is limited to 255 blocks of SHA-256 output (RFC 5869, section 2.3).
	if (length == 0 || length > 255 * 32)
		return std::unexpected(KeyError::InvalidLength);

	std::unique_ptr<EVP_KDF, decltype(&EVP_KDF_free)> kdf(EVP_KDF_fetch(nullptr, "HKDF", nullptr), EVP_KDF_free);
	std::unique_ptr<EVP_KDF_CTX, decltype(&EVP_KDF_CTX_free)> ctx(
		kdf ? EVP_KDF_CTX_new(kdf.get()) : nullptr, EVP_KDF_CTX_free);
	if (!ctx)
		return std::unexpected(KeyError::KdfFailure);

	std::string digest = "SHA256";
	OSSL_PARAM params[] = {
		OSSL_PARAM_construct_utf8_string(OSSL_KDF_PARAM_DIGEST, digest.data(), digest.size()),
		OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_KEY, const_cast<char*>(master.data()), master.size()),
		OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_SALT, const_cast<char*>(salt.data()), salt.size()),
		OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_INFO, const_cast<char*>(info.data()), info.size()),
		OSSL_PARAM_construct_end()
	};

	std::string out(length, '\0');
	if (EVP_KDF_derive(ctx.get(), reinterpret_cast<unsigned char*>(out.data()), out.size(), params) != 1)
	{
		OPENSSL_cleanse(out.data(), out.size());
		return std::unexpected(KeyError::KdfFailure);
	}
	return out;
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
 // Reads the signing key first and throws `std::logic_error` when none is set, so a token is never signed
 // with a default key. The header carries the key id as `kid` unless the key is the legacy empty-id key.
 // `now` and `expireTime` are `std::chrono::system_clock` time points; the builder converts them to whole
 // seconds. The signature is produced by `Hs256ConstantTime`, which uses the key through a shared pointer.
std::string JWTHandler::create(const std::string& username, const std::vector<std::string>& roles, const std::chrono::duration<int>& tokenDuration)
{
	std::string kid;
	const SecretKeyPtr key = currentSigningKey(kid);
	if (!key)
		throw std::logic_error("TK4CPP::JWT: no secret key set; call JWTHandler::setSecretKey() or addSigningKey() before create()");

	const std::chrono::time_point<std::chrono::system_clock> now = std::chrono::system_clock::now();
	const std::chrono::time_point<std::chrono::system_clock> expireTime = now + tokenDuration;

	// The builder is an lvalue: its setters return references, so a temporary would dangle.
	auto builder = jwt::create();
	builder.set_type("JWS")
		.set_not_before(now)
		.set_expires_at(expireTime)
		.set_issuer("auth0")
		.set_payload_claim("user", jwt::claim(username))
		.set_payload_claim("roles", jwt::claim(roles.begin(), roles.end()));

	if (!kid.empty())
		builder.set_key_id(kid);

	return builder.sign(Hs256ConstantTime{ key });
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
 // The token is decoded first, inside the `try` block. Its `kid` header selects the key, and a token with no
 // `kid` selects the legacy key. When no key has that id, the function returns `false`. The verifier is then
 // built with the optional issuer and claim checks, and it allows only HS256 with the selected key. Any
 // `std::exception` produces `false`, except `std::bad_alloc`, which is rethrown so that memory exhaustion is
 // not reported as an invalid token.
bool JWTHandler::validate(const std::string& token, const std::string& issuer, const std::map<std::string,std::string>& claims)
{
	try
	{
		const auto decoded = jwt::decode(token);
		const std::string kid = decoded.has_key_id() ? decoded.get_key_id() : std::string{};

		const SecretKeyPtr key = findKey(kid);
		if (!key)
			return false;

		auto verifier = jwt::verify();

		if (!issuer.empty())
			verifier = verifier.with_issuer(issuer);

		for (const auto& [name, value] : claims)
			verifier = verifier.with_claim(name, jwt::claim(std::string(value)));

		verifier = verifier.allow_algorithm(Hs256ConstantTime{ key });
		verifier.verify(decoded);
		return true;
	}
	catch (const std::bad_alloc&)
	{
		throw;
	}
	catch (const std::exception&)
	{
		return false;
	}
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
