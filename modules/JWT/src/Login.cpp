/**
 * @file Login.cpp
 * @brief Implementation of the operator directory and the login service.
 *
 * @details
 * Password hashing and checking go through TK4CPP::Crypto (PBKDF2-HMAC-SHA256). The decoy hash is computed once,
 * when the service is created, so a failed lookup costs the same time as a failed password.
 *
 * @see include/TK4CPP/JWT/Login.h
 */
#include "TK4CPP/JWT/Login.h"

#include <algorithm>
#include <map>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "TK4CPP/Crypto/Crypto.h"

namespace TK4CPP::JWT {

namespace {

constexpr std::size_t kMaxUsernameLength = 128;
constexpr std::size_t kMaxRoleLength = 64;
/// Bound on tracked usernames. Unknown names are tracked too, so an attacker could otherwise grow the table forever.
constexpr std::size_t kMaxTrackedUsernames = 10000;

TokenError configError(std::string message) {
    return TokenError{TokenErrorCode::InvalidConfiguration, std::move(message)};
}

bool validUsername(std::string_view name) {
    if (name.empty() || name.size() > kMaxUsernameLength) {
        return false;
    }
    return std::all_of(name.begin(), name.end(), [](char c) {
        const bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        return alnum || c == '.' || c == '_' || c == '@' || c == '-';
    });
}

bool validRole(std::string_view role) {
    if (role.empty() || role.size() > kMaxRoleLength) {
        return false;
    }
    return std::all_of(role.begin(), role.end(), [](char c) {
        const bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        return alnum || c == '.' || c == '_' || c == ':' || c == '-';
    });
}

bool validRoles(const std::vector<std::string>& roles) {
    return std::all_of(roles.begin(), roles.end(), [](const std::string& r) { return validRole(r); });
}

/// Splits on a single character, keeping empty fields.
std::vector<std::string_view> split(std::string_view text, char separator) {
    std::vector<std::string_view> out;
    std::size_t start = 0;
    while (true) {
        const std::size_t at = text.find(separator, start);
        if (at == std::string_view::npos) {
            out.push_back(text.substr(start));
            return out;
        }
        out.push_back(text.substr(start, at - start));
        start = at + 1;
    }
}

std::string joinRoles(const std::vector<std::string>& roles) {
    std::string out;
    for (std::size_t i = 0; i < roles.size(); ++i) {
        if (i != 0) {
            out += ',';
        }
        out += roles[i];
    }
    return out;
}

} // namespace

// ---- OperatorDirectory ------------------------------------------------------------------------

OperatorDirectory::OperatorDirectory() = default;

TokenResult<void> OperatorDirectory::addOperator(std::string username, std::string_view password,
                                                 std::vector<std::string> roles) {
    if (!validUsername(username)) {
        return std::unexpected(configError("username has characters or a length that is not allowed"));
    }
    if (!validRoles(roles)) {
        return std::unexpected(configError("a role has characters or a length that is not allowed"));
    }
    auto hash = Crypto::hashPassword(password);
    if (!hash) {
        return std::unexpected(TokenError{TokenErrorCode::InternalFailure, hash.error().message});
    }
    return addOperatorWithHash(std::move(username), std::move(*hash), std::move(roles));
}

TokenResult<void> OperatorDirectory::addOperatorWithHash(std::string username, std::string encodedHash,
                                                         std::vector<std::string> roles) {
    if (!validUsername(username)) {
        return std::unexpected(configError("username has characters or a length that is not allowed"));
    }
    if (!validRoles(roles)) {
        return std::unexpected(configError("a role has characters or a length that is not allowed"));
    }
    // Checking the hash format needs no password: passwordNeedsRehash() parses the string and fails on a bad layout.
    if (!Crypto::passwordNeedsRehash(encodedHash, 0)) {
        return std::unexpected(configError("stored password hash is malformed"));
    }
    std::lock_guard lock(mutex_);
    if (accounts_.contains(username)) {
        return std::unexpected(configError("username already exists"));
    }
    accounts_.emplace(std::move(username), Account{std::move(encodedHash), std::move(roles)});
    return {};
}

bool OperatorDirectory::removeOperator(std::string_view username) {
    std::lock_guard lock(mutex_);
    const auto found = accounts_.find(username);
    if (found == accounts_.end()) {
        return false;
    }
    accounts_.erase(found);
    return true;
}

std::optional<OperatorDirectory::Account> OperatorDirectory::find(std::string_view username) const {
    std::lock_guard lock(mutex_);
    const auto found = accounts_.find(username);
    if (found == accounts_.end()) {
        return std::nullopt;
    }
    return found->second;
}

TokenResult<void> OperatorDirectory::replaceHash(std::string_view username, std::string encodedHash) {
    if (!Crypto::passwordNeedsRehash(encodedHash, 0)) {
        return std::unexpected(configError("stored password hash is malformed"));
    }
    std::lock_guard lock(mutex_);
    const auto found = accounts_.find(username);
    if (found == accounts_.end()) {
        return std::unexpected(configError("no operator has this username"));
    }
    found->second.encodedHash = std::move(encodedHash);
    return {};
}

std::size_t OperatorDirectory::size() const {
    std::lock_guard lock(mutex_);
    return accounts_.size();
}

std::string OperatorDirectory::serialize() const {
    std::lock_guard lock(mutex_);
    std::string out;
    for (const auto& [name, account] : accounts_) {
        out += name;
        out += '\t';
        out += account.encodedHash;
        out += '\t';
        out += joinRoles(account.roles);
        out += '\n';
    }
    return out;
}

TokenResult<std::shared_ptr<OperatorDirectory>> OperatorDirectory::parse(std::string_view text) {
    auto directory = std::make_shared<OperatorDirectory>();
    std::size_t lineNumber = 0;
    for (const std::string_view line : split(text, '\n')) {
        ++lineNumber;
        std::string_view content = line;
        if (!content.empty() && content.back() == '\r') {
            content.remove_suffix(1);
        }
        if (content.empty() || content.front() == '#') {
            continue;
        }
        const auto fields = split(content, '\t');
        if (fields.size() != 3) {
            return std::unexpected(configError("line " + std::to_string(lineNumber) + " must have three tab-separated fields"));
        }
        std::vector<std::string> roles;
        if (!fields[2].empty()) {
            for (const std::string_view role : split(fields[2], ',')) {
                roles.emplace_back(role);
            }
        }
        auto added = directory->addOperatorWithHash(std::string(fields[0]), std::string(fields[1]), std::move(roles));
        if (!added) {
            return std::unexpected(TokenError{TokenErrorCode::InvalidConfiguration,
                                              "line " + std::to_string(lineNumber) + ": " + added.error().message});
        }
    }
    return directory;
}

// ---- OperatorLogin ----------------------------------------------------------------------------

TokenResult<std::shared_ptr<OperatorLogin>> OperatorLogin::create(std::shared_ptr<OperatorDirectory> directory,
                                                                  Signer signer, LoginPolicy policy) {
    if (!directory) {
        return std::unexpected(configError("directory must not be null"));
    }
    if (policy.audience.empty()) {
        return std::unexpected(configError("audience must not be empty"));
    }
    if (policy.tokenLifetime <= std::chrono::seconds{0} || policy.tokenLifetime > kMaxTokenLifetime) {
        return std::unexpected(configError("token lifetime must be positive and at most 24 hours"));
    }
    if (policy.maxFailures == 0) {
        return std::unexpected(configError("maxFailures must be at least 1"));
    }
    if (policy.decoyIterations < Crypto::kMinPasswordIterationsToHash ||
        policy.decoyIterations > Crypto::kMaxPasswordIterations) {
        return std::unexpected(configError("decoy iteration count is out of bounds"));
    }

    // The decoy password is random bytes, so no operator can match it by chance.
    auto random = Crypto::randomBytes(32);
    if (!random) {
        return std::unexpected(TokenError{TokenErrorCode::InternalFailure, random.error().message});
    }
    std::string decoyPassword;
    decoyPassword.reserve(random->size());
    for (const std::byte b : *random) {
        decoyPassword += static_cast<char>(b);
    }
    auto decoy = Crypto::hashPassword(decoyPassword, Crypto::PasswordHashParams{policy.decoyIterations});
    if (!decoy) {
        return std::unexpected(TokenError{TokenErrorCode::InternalFailure, decoy.error().message});
    }
    return std::shared_ptr<OperatorLogin>(
        new OperatorLogin(std::move(directory), std::move(signer), std::move(policy), std::move(*decoy)));
}

void OperatorLogin::recordFailure(const std::string& username, TimePoint now) {
    if (attempts_.size() >= kMaxTrackedUsernames && !attempts_.contains(username)) {
        // Drop entries whose lockout has ended. Entries still locked stay, so the lock cannot be cleared by flooding.
        std::erase_if(attempts_, [now](const auto& entry) { return entry.second.lockedUntil <= now; });
    }
    Attempts& attempts = attempts_[username];
    ++attempts.failures;
    if (attempts.failures >= policy_.maxFailures) {
        attempts.lockedUntil = now + policy_.lockout;
    }
}

TokenResult<std::string> OperatorLogin::login(std::string_view username, std::string_view password, TimePoint now) {
    const std::string name(username);
    {
        std::lock_guard lock(mutex_);
        const auto found = attempts_.find(name);
        if (found != attempts_.end()) {
            if (found->second.lockedUntil > now) {
                return std::unexpected(TokenError{TokenErrorCode::AccountLocked, "too many failed attempts"});
            }
            if (found->second.lockedUntil != TimePoint{}) {
                // The lockout is over: start counting again.
                attempts_.erase(found);
            }
        }
    }

    // Password lengths outside the hashing bounds cannot match any stored hash. Reject them without hashing.
    if (password.empty() || password.size() > Crypto::kMaxPasswordBytes || name.empty()) {
        std::lock_guard lock(mutex_);
        recordFailure(name, now);
        return std::unexpected(TokenError{TokenErrorCode::InvalidCredentials, "invalid username or password"});
    }

    const auto account = directory_->find(name);
    // Always run one hash check, against the decoy when the username is unknown, so both branches cost the same.
    const std::string& hashToCheck = account ? account->encodedHash : decoyHash_;
    auto matches = Crypto::verifyPassword(password, hashToCheck);
    if (!matches) {
        return std::unexpected(TokenError{TokenErrorCode::InternalFailure, matches.error().message});
    }
    if (!account || !*matches) {
        std::lock_guard lock(mutex_);
        recordFailure(name, now);
        return std::unexpected(TokenError{TokenErrorCode::InvalidCredentials, "invalid username or password"});
    }

    {
        std::lock_guard lock(mutex_);
        attempts_.erase(name);
    }

    // Upgrade an old hash while the password is available. A failed upgrade does not block the login.
    auto needsRehash = Crypto::passwordNeedsRehash(account->encodedHash, Crypto::kDefaultPasswordIterations);
    if (needsRehash && *needsRehash) {
        auto fresh = Crypto::hashPassword(password);
        if (fresh) {
            (void)directory_->replaceHash(name, std::move(*fresh));
        }
    }

    Claims claims;
    claims.subject = name;
    claims.audience = {policy_.audience};
    claims.roles = account->roles;
    return signer_.issue(claims, policy_.tokenLifetime, now);
}

} // namespace TK4CPP::JWT
