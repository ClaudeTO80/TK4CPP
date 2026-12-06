/**
 * @file Version.h
 * @brief Defines the Version class for managing version information.
 * @details
 * The Version class provides an interface to represent and compare software versions
 * composed of four components: major, minor, patch, and tweak.
 *
 * Instances are immutable after construction and are created only through Version::create(), which returns a
 * std::shared_ptr. The components are plain int values; no range check is made, so negative numbers are accepted.
 *
 * @since 0.1.0
 * @see https://semver.org/ for the Semantic Versioning specification.
 */

#pragma once

#include <compare>
#include <memory>

#include "TK4CPP/Utility/Export.h"

/**
 * @namespace TK4CPP
 * @brief Main namespace for the TK4CPP project.
 */
namespace TK4CPP
{
    /**
     * @namespace TK4CPP::Utility
     * @brief Namespace for general utilities in TK4CPP.
     */
    namespace Utility
    {
        /**
         * @class Version
         * @brief Represents a version with major, minor, patch, and tweak components.
         * @details
         * The Version class encapsulates version information following the
         * <b>major.minor.patch.tweak</b> scheme. It allows creation, access to individual
         * components, and comparison between versions.
         *
         * Ordering is the lexicographic order of the tuple (major, minor, patch, tweak). The
         * comparison operators are therefore those of a four-element tuple of int, and "1.10.0" is
         * greater than "1.9.0" (numeric, not textual, comparison). Versions with equal components
         * compare equal even though they were created by different calls.
         *
         * Thread safety: a Version is immutable, so concurrent calls to its const members are safe.
         * Version::create() has no shared state.
         *
         * Example usage:
         * @code
         * auto v1 = TK4CPP::Utility::Version::create(1, 2, 3, 0);
         * auto v2 = TK4CPP::Utility::Version::create(1, 2, 4, 0);
         * if (*v1 < *v2) {
         *     // v1 is older than v2
         * }
         * @endcode
         *
         * @invariant The four components are the values passed to create(); they are never changed afterwards.
         * @since 0.1.0
         * @see https://semver.org/
         */
        class TK4CPP_UTILITY_EXPORT Version
        {
        public:
            /**
             * @brief Creates a new Version object.
             * @details Allocates one Version with a raw new and wraps it in a std::shared_ptr. The components are
             *          stored as given, without validation.
             * @param major Major version number.
             * @param minor Minor version number.
             * @param patch Patch version number.
             * @param tweak Tweak version number.
             * @return std::shared_ptr<Version> Shared pointer to the created Version object. Never null on return.
             * @throws std::bad_alloc if the object or the shared control block cannot be allocated. Nothing leaks
             *         in that case, because std::shared_ptr deletes the raw pointer when its constructor throws.
             * @warning Negative or otherwise out-of-range components are accepted and compared as plain integers.
             *
             * @note Use this static method to create new Version instances.
             */
            static std::shared_ptr<Version> create(int major, int minor, int patch, int tweak);

            /**
             * @brief Three-way comparison between two versions.
             * @param other The version to compare with.
             * @return std::strong_ordering Result of the comparison: less, equal, or greater.
             *
             * @details
             * Components are compared lexicographically in the order
             * major, minor, patch, tweak. This also enables <tt>&lt;</tt>, <tt>&gt;</tt>,
             * <tt>&lt;=</tt> and <tt>&gt;=</tt> on <tt>Version</tt> values.
             *
             * @par Algorithm
             *      Compare the tuples (major, minor, patch, tweak) with std::tie() and the three-way operator of
             *      std::tuple. The first unequal component decides the result.
             * @par Complexity
             *      O(1).
             * @see https://en.cppreference.com/w/cpp/utility/compare/strong_ordering
             */
            std::strong_ordering operator<=>(const Version& other) const;

            /**
             * @brief Equality comparison between two versions.
             * @param other The version to compare with.
             * @return true if all four components are equal.
             */
            bool operator==(const Version& other) const;

            /**
             * @brief Three-way comparison against a version held by a shared pointer.
             * @param other Shared pointer to the version to compare with; must not be null.
             * @return std::strong_ordering Result of the comparison.
             * @pre @p other is not null. A null pointer is dereferenced and the behaviour is undefined.
             * @see operator<=>(const Version&) const
             */
            std::strong_ordering operator<=>(const std::shared_ptr<Version>& other) const;

            /**
             * @brief Gets the major version number.
             * @return int Major version number.
             */
            int getMajor() const;

            /**
             * @brief Gets the minor version number.
             * @return int Minor version number.
             */
            int getMinor() const;

            /**
             * @brief Gets the patch version number.
             * @return int Patch version number.
             */
            int getPatch() const;

            /**
             * @brief Gets the tweak version number.
             * @return int Tweak version number.
             */
            int getTweak() const;

        private:
            /**
             * @brief Constructs a Version object.
             * @param major Major version number.
             * @param minor Minor version number.
             * @param patch Patch version number.
             * @param tweak Tweak version number.
             *
             * @note The constructor is private. Use Version::create to instantiate.
             */
            Version(int major, int minor, int patch, int tweak);

            int m_major; ///< Major version number.
            int m_minor; ///< Minor version number.
            int m_patch; ///< Patch version number.
            int m_tweak; ///< Tweak version number.
        };
    }
}
