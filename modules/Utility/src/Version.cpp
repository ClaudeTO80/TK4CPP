/**
 * @file Version.cpp
 * @brief Implementation of the Version class (factory, comparisons and accessors).
 * @details All comparison operators delegate to a single lexicographic comparison of the four components. The
 *          constructor is private, so Version::create() is the only way to make an object.
 */

#include "TK4CPP/Utility/Version.h"

#include <tuple>

using namespace TK4CPP::Utility;

/**
 * @brief Create a shared Version; see Version::create() in Version.h.
 * @param major Major component.
 * @param minor Minor component.
 * @param patch Patch component.
 * @param tweak Tweak component.
 * @return A new shared Version.
 */
std::shared_ptr<Version> Version::create(int major, int minor, int patch, int tweak)
{
	return std::shared_ptr<Version>(new Version(major, minor, patch, tweak));
}

/**
 * @brief Lexicographic three-way comparison of (major, minor, patch, tweak).
 * @param other Version to compare with.
 * @return The strong ordering of this relative to @p other.
 */
std::strong_ordering Version::operator<=>(const Version& other) const
{
	return std::tie(m_major, m_minor, m_patch, m_tweak)
	   <=> std::tie(other.m_major, other.m_minor, other.m_patch, other.m_tweak);
}

/**
 * @brief Equality of all four components.
 * @param other Version to compare with.
 * @return True if every component is equal.
 */
bool Version::operator==(const Version& other) const
{
	return std::tie(m_major, m_minor, m_patch, m_tweak)
	    == std::tie(other.m_major, other.m_minor, other.m_patch, other.m_tweak);
}

/**
 * @brief Compare with a version held by a shared pointer.
 * @details Dereferences @p other without a null check, so the caller must guarantee a non-null pointer.
 * @param other Shared pointer to compare with; must not be null.
 * @return The strong ordering of this relative to *other.
 */
std::strong_ordering Version::operator<=>(const std::shared_ptr<Version>& other) const
{
	return *this <=> *other;
}

/**
 * @brief Major component.
 * @return The major number passed to create().
 */
int Version::getMajor() const { return m_major; }

/**
 * @brief Minor component.
 * @return The minor number passed to create().
 */
int Version::getMinor() const { return m_minor; }

/**
 * @brief Patch component.
 * @return The patch number passed to create().
 */
int Version::getPatch() const { return m_patch; }

/**
 * @brief Tweak component.
 * @return The tweak number passed to create().
 */
int Version::getTweak() const { return m_tweak; }

/**
 * @brief Store the four components; called only from create().
 * @param major Major component.
 * @param minor Minor component.
 * @param patch Patch component.
 * @param tweak Tweak component.
 */
Version::Version(int major, int minor, int patch, int tweak) : m_major(major), m_minor(minor), m_patch(patch), m_tweak(tweak) {}
