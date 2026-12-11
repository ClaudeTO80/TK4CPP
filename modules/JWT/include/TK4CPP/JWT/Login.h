/**
 * @file Login.h
 * @brief Operator login: a directory of password hashes and a login service that issues asymmetric tokens.
 *
 * @details
 * OperatorDirectory keeps one PBKDF2-SHA256 hash per operator (see TK4CPP::Crypto::hashPassword) together with
 * the operator's roles. It is read and written through text: serialize() and parse() move it to and from a
 * file. The file contains hashes only, never passwords.
 *
 * OperatorLogin checks a username and password, then issues a token through a Signer. It applies three
 * protections:
 *  - Every attempt runs a password hash, including attempts for unknown usernames, against a decoy hash with the
 *    same iteration count. Response time does not reveal whether a username exists.
 *  - Unknown usernames and wrong passwords return the same error, InvalidCredentials.
 *  - After `maxFailures` failed attempts for one username, that username is locked for `lockout`. Locking applies
 *    to every username, existing or not, so it does not reveal which accounts exist.
 *
 * A hash created with fewer iterations than the current default is replaced at the next successful login, while
 * the password is still in hand.
 *
 * @par References
 *  - [OWASP Authentication Cheat Sheet](https://cheatsheetseries.owasp.org/cheatsheets/Authentication_Cheat_Sheet.html)
 */
#pragma once

#include <chrono>
#include <cstddef>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "TK4CPP/JWT/Export.h"
#include "TK4CPP/JWT/Token.h"

namespace TK4CPP::JWT {

/**
 * @brief Thread-safe directory of operators: username, password hash and roles.
 *
 * @details
 * Usernames are 1 to 128 characters from letters, digits, `.`, `_`, `@` and `-`. Roles are 1 to 64
 * characters from letters, digits, `.`, `_`, `:` and `-`. Neither can contain a tab or a newline, so the text
 * form stays one line per operator.
 */
class TK4CPP_JWT_EXPORT OperatorDirectory {
public:
    /** @brief Public view of one operator. The hash is included so the login service can check it. */
    struct Account {
        std::string encodedHash;          ///< PHC string from TK4CPP::Crypto::hashPassword().
        std::vector<std::string> roles;   ///< Roles copied into the `roles` claim of issued tokens.
    };

    /** @brief Creates an empty directory. */
    OperatorDirectory();

    /**
     * @brief Adds an operator, hashing the password with the default iteration count.
     *
     * @param username Unique username. See the class notes for the allowed characters.
     * @param password Password. Stored only as a hash.
     * @param roles Roles to grant.
     * @return Success, `InvalidConfiguration` for a bad username or role, `AlreadyExists`-style
     *         `InvalidConfiguration` for a duplicate, or `InternalFailure` when hashing fails.
     */
    TokenResult<void> addOperator(std::string username, std::string_view password, std::vector<std::string> roles);

    /**
     * @brief Adds an operator whose password is already hashed (for example, loaded from a file).
     *
     * @param username Unique username.
     * @param encodedHash PHC string. Must be a PBKDF2-SHA256 hash this module can verify.
     * @param roles Roles to grant.
     * @return Success, `InvalidConfiguration` for a bad username, role or duplicate, or `InvalidFormat`-style
     *         `InvalidConfiguration` when the hash is malformed.
     */
    TokenResult<void> addOperatorWithHash(std::string username, std::string encodedHash, std::vector<std::string> roles);

    /**
     * @brief Removes an operator. Tokens already issued for that operator stay valid until they expire.
     * @param username Username to remove.
     * @return `true` when an operator was removed, `false` when none had that name.
     */
    bool removeOperator(std::string_view username);

    /**
     * @brief Returns the stored account for a username.
     * @param username Username to look up.
     * @return The account, or `std::nullopt` when no operator has that name.
     */
    std::optional<Account> find(std::string_view username) const;

    /**
     * @brief Replaces the stored hash of an operator, keeping its roles. Used to upgrade old hashes.
     * @param username Existing operator.
     * @param encodedHash New PHC string.
     * @return Success, or `InvalidConfiguration` when the operator does not exist or the hash is malformed.
     */
    TokenResult<void> replaceHash(std::string_view username, std::string encodedHash);

    /**
     * @brief Number of operators.
     * @return The count.
     */
    std::size_t size() const;

    /**
     * @brief Writes the directory as text: one line per operator, `username<TAB>phc<TAB>role,role`.
     *
     * @details
     * The output contains password hashes. Store it with owner-only file permissions.
     *
     * @return The text, sorted by username.
     */
    std::string serialize() const;

    /**
     * @brief Reads a directory written by serialize(). Blank lines and lines starting with `#` are ignored.
     * @param text Text to read.
     * @return The directory, or `InvalidConfiguration` for any line that does not follow the format.
     */
    static TokenResult<std::shared_ptr<OperatorDirectory>> parse(std::string_view text);

private:
    mutable std::mutex mutex_;
    std::map<std::string, Account, std::less<>> accounts_;
};

/**
 * @brief Settings of an OperatorLogin.
 */
struct TK4CPP_JWT_EXPORT LoginPolicy {
    /// Value written to `aud` of issued tokens. Must be non-empty.
    std::string audience;

    /// Lifetime of issued tokens. Must be positive and at most kMaxTokenLifetime.
    std::chrono::seconds tokenLifetime{std::chrono::minutes{15}};

    /// Failed attempts for one username before it is locked. Must be at least 1.
    std::size_t maxFailures = 5;

    /// How long a locked username stays locked.
    std::chrono::seconds lockout{std::chrono::minutes{15}};

    /// Iteration count of the decoy hash. It should match the hashes stored in the directory.
    std::uint32_t decoyIterations = 600000;
};

/**
 * @brief Checks operator credentials and issues tokens through a Signer.
 *
 * @details
 * All methods are thread-safe. The directory is shared, so changes made through it are seen by the next login.
 */
class TK4CPP_JWT_EXPORT OperatorLogin {
public:
    /**
     * @brief Creates a login service.
     *
     * @param directory Operator directory. Must not be null.
     * @param signer Signer with an active key. Copied into the service.
     * @param policy Settings. See LoginPolicy.
     * @return The service, or `InvalidConfiguration` for an empty audience, a lifetime out of range, a zero failure
     *         limit, or a decoy hash that cannot be made.
     */
    static TokenResult<std::shared_ptr<OperatorLogin>> create(std::shared_ptr<OperatorDirectory> directory,
                                                              Signer signer, LoginPolicy policy);

    /**
     * @brief Checks a username and password and issues a token on success.
     *
     * @param username Username as entered.
     * @param password Password as entered.
     * @param now Current time. Used for lockout and for the token's issue and expiry times.
     * @return The compact token with the operator's roles, `InvalidCredentials` for any wrong username or password,
     *         `AccountLocked` while the username is locked, or `InternalFailure` if the stored hash is unusable.
     */
    TokenResult<std::string> login(std::string_view username, std::string_view password, TimePoint now);

private:
    struct Attempts {
        std::size_t failures = 0;
        TimePoint lockedUntil{};
    };

    OperatorLogin(std::shared_ptr<OperatorDirectory> directory, Signer signer, LoginPolicy policy,
                  std::string decoyHash)
        : directory_(std::move(directory)), signer_(std::move(signer)), policy_(std::move(policy)),
          decoyHash_(std::move(decoyHash)) {}

    void recordFailure(const std::string& username, TimePoint now);

    std::shared_ptr<OperatorDirectory> directory_;
    Signer signer_;
    LoginPolicy policy_;
    std::string decoyHash_;
    std::mutex mutex_;
    std::map<std::string, Attempts, std::less<>> attempts_;
};

} // namespace TK4CPP::JWT
