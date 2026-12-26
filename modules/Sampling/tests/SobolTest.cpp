#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <set>
#include <vector>

#include "TK4CPP/Sampling/Sobol.h"

using TK4CPP::Sampling::Error;
using TK4CPP::Sampling::ErrorCode;
using TK4CPP::Sampling::Sobol;

namespace {

using Points = std::vector<std::vector<double>>;

// Degree s of the primitive polynomial of each dimension (dimension 1 has the degree-1 polynomial x + 1).
constexpr std::size_t degreeOf[Sobol::maxDimension] = {1, 1, 2, 3, 3, 4, 4, 5, 5, 5, 5};

// Smallest t for which the first 2^m points of dimensions (i, j) form a (t, m, 2)-net: every elementary interval of
// volume 2^(t-m) holds exactly 2^t points.
std::size_t smallestNetParameter(const Points& pts, std::size_t i, std::size_t j, std::size_t m)
{
    for (std::size_t t = 0; t <= m; ++t) {
        bool isNet = true;
        const std::size_t rest = m - t;
        for (std::size_t b1 = 0; b1 <= rest && isNet; ++b1) {
            const std::size_t b2 = rest - b1;
            const std::size_t cells1 = std::size_t{1} << b1;
            const std::size_t cells2 = std::size_t{1} << b2;
            std::vector<std::size_t> count(cells1 * cells2, 0);
            for (std::size_t p = 0; p < (std::size_t{1} << m); ++p) {
                const auto c1 = static_cast<std::size_t>(std::floor(pts[p][i] * static_cast<double>(cells1)));
                const auto c2 = static_cast<std::size_t>(std::floor(pts[p][j] * static_cast<double>(cells2)));
                ++count[c1 * cells2 + c2];
            }
            for (std::size_t c : count)
                if (c != (std::size_t{1} << t)) {
                    isNet = false;
                    break;
                }
        }
        if (isNet)
            return t;
    }
    return m + 1;
}

}  // namespace

TEST(SobolCreate, RejectsDimensionsOutOfRange)
{
    auto zero = Sobol::create(0);
    ASSERT_FALSE(zero.has_value());
    EXPECT_EQ(zero.error().code, ErrorCode::DimensionOutOfRange);

    auto tooMany = Sobol::create(Sobol::maxDimension + 1);
    ASSERT_FALSE(tooMany.has_value());
    EXPECT_EQ(tooMany.error().code, ErrorCode::DimensionOutOfRange);

    EXPECT_TRUE(Sobol::create(1).has_value());
    EXPECT_TRUE(Sobol::create(Sobol::maxDimension).has_value());
}

TEST(SobolSequence, FirstDimensionIsVanDerCorputInGrayCodeOrder)
{
    auto pts = Sobol::generate(1, 8);
    ASSERT_TRUE(pts.has_value());
    const std::vector<double> expected = {0.0, 0.5, 0.75, 0.25, 0.375, 0.875, 0.625, 0.125};
    ASSERT_EQ(pts->size(), expected.size());
    for (std::size_t n = 0; n < expected.size(); ++n)
        EXPECT_DOUBLE_EQ((*pts)[n][0], expected[n]) << "point " << n;
}

TEST(SobolSequence, PointsLieInTheUnitCubeAndAreDistinct)
{
    auto pts = Sobol::generate(Sobol::maxDimension, 256);
    ASSERT_TRUE(pts.has_value());
    std::set<std::vector<double>> unique;
    for (const auto& p : *pts) {
        // Prvalue, not a reference: on Windows the DLL does not export the storage of maxDimension.
        ASSERT_EQ(p.size(), std::size_t{Sobol::maxDimension});
        for (double x : p) {
            EXPECT_GE(x, 0.0);
            EXPECT_LT(x, 1.0);
        }
        unique.insert(p);
    }
    EXPECT_EQ(unique.size(), 256u);
}

TEST(SobolSequence, EveryDimensionIsStratifiedOnItsFirstPowerOfTwoPoints)
{
    // Each coordinate, taken alone, puts exactly one of the first 2^8 points in each interval of width 2^-8.
    const std::size_t n = 256;
    auto pts = Sobol::generate(Sobol::maxDimension, n);
    ASSERT_TRUE(pts.has_value());
    for (std::size_t j = 0; j < Sobol::maxDimension; ++j) {
        std::set<std::size_t> bins;
        for (const auto& p : *pts)
            bins.insert(static_cast<std::size_t>(std::floor(p[j] * static_cast<double>(n))));
        EXPECT_EQ(bins.size(), n) << "dimension " << j + 1;
    }
}

TEST(SobolSequence, TwoDimensionalProjectionsAreNetsWithTheExpectedQuality)
{
    // Pairs of dimensions over the first 2^8 points. The observed t is compared with (s_i - 1) + (s_j - 1), the
    // quality predicted by the polynomial degrees. A value above that bound means a wrong primitive polynomial or
    // initial direction number, and the test reports the pair.
    const std::size_t m = 8;
    auto pts = Sobol::generate(Sobol::maxDimension, std::size_t{1} << m);
    ASSERT_TRUE(pts.has_value());
    for (std::size_t i = 0; i < Sobol::maxDimension; ++i)
        for (std::size_t j = i + 1; j < Sobol::maxDimension; ++j) {
            const std::size_t t = smallestNetParameter(*pts, i, j, m);
            const std::size_t bound = (degreeOf[i] - 1) + (degreeOf[j] - 1);
            EXPECT_LE(t, bound) << "dimensions " << i + 1 << " and " << j + 1;
        }
}

TEST(SobolSequence, DimensionOneAndTwoFormAStrictNetWithTwoPoints)
{
    // Dimensions 1 and 2 are both degree 1: their first 4 points form a (0, 2, 2)-net, one point per quadrant.
    auto pts = Sobol::generate(2, 4);
    ASSERT_TRUE(pts.has_value());
    EXPECT_EQ(smallestNetParameter(*pts, 0, 1, 2), 0u);
}

TEST(SobolSequence, IsDeterministicAndResetRestartsIt)
{
    auto a = Sobol::create(4);
    auto b = Sobol::create(4);
    ASSERT_TRUE(a.has_value());
    ASSERT_TRUE(b.has_value());

    std::vector<std::vector<double>> first;
    for (int n = 0; n < 20; ++n) {
        auto pa = a->next();
        auto pb = b->next();
        ASSERT_TRUE(pa.has_value());
        ASSERT_TRUE(pb.has_value());
        EXPECT_EQ(*pa, *pb);
        first.push_back(*pa);
    }
    EXPECT_EQ(a->index(), 20u);

    a->reset();
    EXPECT_EQ(a->index(), 0u);
    for (int n = 0; n < 20; ++n) {
        auto p = a->next();
        ASSERT_TRUE(p.has_value());
        EXPECT_EQ(*p, first[static_cast<std::size_t>(n)]);
    }
}

TEST(SobolSequence, GenerateWithZeroCountIsEmpty)
{
    auto pts = Sobol::generate(3, 0);
    ASSERT_TRUE(pts.has_value());
    EXPECT_TRUE(pts->empty());
}
