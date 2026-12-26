/**
 * @file Sobol.h
 * @brief Sobol low-discrepancy sequence in up to 11 dimensions.
 *
 * Points are produced in Gray-code order (Antonov and Saleev): the k-th point is obtained from the previous one by
 * one XOR with a direction number. The first dimension is the van der Corput sequence in base 2; the others use
 * primitive polynomials over GF(2) and initial direction numbers in the style of the Joe and Kuo table
 * (new-joe-kuo-6.21201, dimensions 2 to 11).
 *
 * @note The initial values were transcribed by hand and have not been checked against the published table. The
 *       tests verify the polynomials and the (t, m, s)-net structure, not the 2D projection quality that the published
 *       values were chosen for. Any odd initial value below 2^k gives a valid net, so the sequence is correct but its
 *       projections may be worse than the published ones.
 *
 * @par Guarantees
 *  - Every coordinate lies in [0, 1) and is an exact multiple of 2^-32.
 *  - For each dimension, the first 2^m points occupy each interval [i/2^m, (i+1)/2^m) exactly once.
 *
 * @par References
 *  - I. M. Sobol, "On the distribution of points in a cube and the approximate evaluation of integrals", 1967.
 *  - S. Joe and F. Y. Kuo, "Constructing Sobol sequences with better two-dimensional projections", SIAM J. Sci.
 *    Comput. 30(5), 2008.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <vector>

#include "TK4CPP/Sampling/Export.h"

namespace TK4CPP::Sampling {

/**
 * @brief Reason why a Sobol operation failed.
 */
enum class ErrorCode {
    DimensionOutOfRange,  ///< The requested dimension is 0 or larger than Sobol::maxDimension.
    SequenceExhausted     ///< The 2^32 - 1 points of the sequence were already produced; call reset() to restart.
};

/**
 * @brief Error reported by the Sampling module.
 */
struct TK4CPP_SAMPLING_EXPORT Error {
    ErrorCode code;      ///< Machine-readable reason.
    std::string message; ///< Human-readable detail.
};

/**
 * @brief Generator of the Sobol sequence.
 *
 * The first point returned is the origin, as in the standard construction. Callers who want to avoid it can call
 * next() once before using the sequence.
 */
class TK4CPP_SAMPLING_EXPORT Sobol {
public:
    /**
     * @brief Largest supported dimension (the number of Joe and Kuo direction tables shipped with the module).
     * @note Pass it by value. Binding it to a reference (for example in EXPECT_EQ) odr-uses it, and on Windows the
     *       DLL does not export the storage of this static constexpr member: the link fails.
     */
    static constexpr std::size_t maxDimension = 11;
    /// Number of points the sequence provides before it is exhausted.
    static constexpr std::uint64_t maxPoints = (std::uint64_t{1} << 32) - 1;

    /**
     * @brief Creates a generator for @p dimension coordinates.
     * @return A generator positioned before its first point, or DimensionOutOfRange when @p dimension is 0 or larger
     *         than maxDimension.
     */
    static std::expected<Sobol, Error> create(std::size_t dimension);

    /// Number of coordinates of each point.
    std::size_t dimension() const noexcept;

    /// Number of points already returned by next(), that is the index of the next point.
    std::uint64_t index() const noexcept;

    /**
     * @brief Returns the next point, with one coordinate per dimension, each in [0, 1).
     * @return SequenceExhausted once maxPoints points were returned.
     */
    std::expected<std::vector<double>, Error> next();

    /// Restarts the sequence from its first point.
    void reset() noexcept;

    /**
     * @brief Convenience: the first @p count points of the sequence in @p dimension dimensions.
     * @return The points in order, or DimensionOutOfRange / SequenceExhausted as for create() and next().
     */
    static std::expected<std::vector<std::vector<double>>, Error> generate(std::size_t dimension, std::size_t count);

private:
    using DirectionNumbers = std::vector<std::uint32_t>;  // 32 entries, bit k-1 of entry c is v_{c+1}

    Sobol(std::size_t dimension, std::vector<DirectionNumbers> directions);

    std::size_t dimension_;
    std::uint64_t index_ = 0;
    std::vector<std::uint32_t> state_;            // current point, one 32-bit fraction per dimension
    std::vector<DirectionNumbers> directions_;    // one row of 32 direction numbers per dimension
};

}  // namespace TK4CPP::Sampling
