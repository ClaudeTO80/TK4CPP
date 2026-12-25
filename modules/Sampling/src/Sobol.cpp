/**
 * @file Sobol.cpp
 * @brief Implementation of TK4CPP::Sampling::Sobol.
 */
#include "TK4CPP/Sampling/Sobol.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace TK4CPP::Sampling {

namespace {

/**
 * @brief Joe and Kuo initial data of one dimension (dimensions 2 to 11).
 * @details @c degree is s, the degree of the primitive polynomial x^s + a_1 x^{s-1} + ... + a_{s-1} x + 1.
 *          Bit (s-1-i) of @c a is a_i, for i = 1..s-1. @c m holds the first s initial direction numbers m_1..m_s,
 *          each odd and below 2^k.
 */
struct JoeKuoEntry {
    std::uint32_t degree;
    std::uint32_t a;
    std::array<std::uint32_t, 5> m;
};

// Rows for dimensions 2..11, in the style of new-joe-kuo-6.21201 (transcribed, not checked against the file).
// Entry j describes dimension j + 2.
constexpr std::array<JoeKuoEntry, Sobol::maxDimension - 1> joeKuoTable{{
    {1, 0, {1, 0, 0, 0, 0}},     // dimension 2:  x + 1
    {2, 1, {1, 3, 0, 0, 0}},     // dimension 3:  x^2 + x + 1
    {3, 1, {1, 3, 1, 0, 0}},     // dimension 4:  x^3 + x + 1
    {3, 2, {1, 1, 1, 0, 0}},     // dimension 5:  x^3 + x^2 + 1
    {4, 1, {1, 1, 3, 3, 0}},     // dimension 6:  x^4 + x + 1
    {4, 4, {1, 3, 5, 13, 0}},    // dimension 7:  x^4 + x^3 + 1
    {5, 2, {1, 1, 5, 5, 17}},    // dimension 8:  x^5 + x^2 + 1
    {5, 4, {1, 1, 5, 5, 5}},     // dimension 9:  x^5 + x^3 + 1
    {5, 7, {1, 1, 7, 11, 19}},   // dimension 10: x^5 + x^3 + x^2 + x + 1
    {5, 11, {1, 1, 5, 1, 1}},    // dimension 11: x^5 + x^4 + x^2 + x + 1
}};

/// Direction numbers v_1..v_32 of the first dimension: v_k = 2^(32-k), the van der Corput sequence.
std::vector<std::uint32_t> vanDerCorputDirections()
{
    std::vector<std::uint32_t> v(32);
    for (std::size_t k = 1; k <= 32; ++k)
        v[k - 1] = std::uint32_t{1} << (32 - k);
    return v;
}

/**
 * @brief Direction numbers of a dimension with a primitive polynomial, from its initial values.
 * @details m_k = 2^s m_{k-s} XOR m_{k-s} XOR (XOR over i of 2^i a_i m_{k-i}), for k > s; then v_k = m_k 2^(32-k).
 */
std::vector<std::uint32_t> polynomialDirections(const JoeKuoEntry& e)
{
    const std::uint32_t s = e.degree;
    std::array<std::uint32_t, 33> m{};  // 1-based: m[1..32]
    for (std::uint32_t k = 1; k <= s; ++k)
        m[k] = e.m[k - 1];

    for (std::uint32_t k = s + 1; k <= 32; ++k) {
        std::uint32_t value = (std::uint32_t{1} << s) * m[k - s] ^ m[k - s];
        for (std::uint32_t i = 1; i < s; ++i) {
            const std::uint32_t a_i = (e.a >> (s - 1 - i)) & 1u;
            if (a_i != 0)
                value ^= (std::uint32_t{1} << i) * m[k - i];
        }
        m[k] = value;
    }

    std::vector<std::uint32_t> v(32);
    for (std::size_t k = 1; k <= 32; ++k)
        v[k - 1] = m[k] << (32 - k);
    return v;
}

}  // namespace

Sobol::Sobol(std::size_t dimension, std::vector<DirectionNumbers> directions)
    : dimension_(dimension), state_(dimension, 0u), directions_(std::move(directions))
{
}

std::expected<Sobol, Error> Sobol::create(std::size_t dimension)
{
    if (dimension == 0 || dimension > maxDimension)
        return std::unexpected(Error{ErrorCode::DimensionOutOfRange,
                                     "dimension must be between 1 and " + std::to_string(maxDimension)});

    std::vector<DirectionNumbers> directions;
    directions.reserve(dimension);
    directions.push_back(vanDerCorputDirections());
    for (std::size_t j = 1; j < dimension; ++j)
        directions.push_back(polynomialDirections(joeKuoTable[j - 1]));

    return Sobol(dimension, std::move(directions));
}

std::size_t Sobol::dimension() const noexcept
{
    return dimension_;
}

std::uint64_t Sobol::index() const noexcept
{
    return index_;
}

std::expected<std::vector<double>, Error> Sobol::next()
{
    if (index_ >= maxPoints)
        return std::unexpected(Error{ErrorCode::SequenceExhausted,
                                     "the sequence has no more than " + std::to_string(maxPoints) + " points"});

    // Gray-code update: the bit flipped between point n and n+1 is the rightmost zero bit of n.
    const auto c = static_cast<std::size_t>(std::countr_one(index_));

    std::vector<double> point(dimension_);
    constexpr double scale = 1.0 / 4294967296.0;  // 2^-32
    for (std::size_t j = 0; j < dimension_; ++j)
        point[j] = static_cast<double>(state_[j]) * scale;

    for (std::size_t j = 0; j < dimension_; ++j)
        state_[j] ^= directions_[j][c];
    ++index_;
    return point;
}

void Sobol::reset() noexcept
{
    index_ = 0;
    std::fill(state_.begin(), state_.end(), 0u);
}

std::expected<std::vector<std::vector<double>>, Error> Sobol::generate(std::size_t dimension, std::size_t count)
{
    auto created = create(dimension);
    if (!created)
        return std::unexpected(created.error());

    Sobol sobol = std::move(*created);
    std::vector<std::vector<double>> points;
    points.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        auto point = sobol.next();
        if (!point)
            return std::unexpected(point.error());
        points.push_back(std::move(*point));
    }
    return points;
}

}  // namespace TK4CPP::Sampling
