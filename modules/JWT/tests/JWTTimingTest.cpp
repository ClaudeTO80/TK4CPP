/**
 * @file JWTTimingTest.cpp
 * @brief Statistical timing test of the signature comparison, in the style of dudect.
 * @details
 * The test measures whether `detail::constantTimeEqual()` takes a time that depends on where the first difference
 * between two buffers lies. It runs only when the environment variable `TK4CPP_JWT_TIMING` is set to `1`. Timing
 * measurements are sensitive to machine load, so the test is off in normal runs and is run on a quiet machine.
 *
 * The method follows dudect (Reparaz, Balasch and Verbauwhede, 2017): two input classes are measured in random
 * order, the samples are cropped at the 99th percentile, and Welch's t-test compares the two classes. The
 * threshold is |t| > 4.5. A positive control, a comparison that stops at the first difference, must cross the
 * threshold. Without that control, a harness that cannot see any leak would pass the constant-time test.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

#include "ConstantTime.h"

namespace
{
	/// Signature of the comparison functions measured by the test.
	using CompareFn = bool (*)(const void*, const void*, std::size_t);

	/// Length of each compared buffer. Long enough that an early exit at byte 0 and one at the last byte differ clearly.
	constexpr std::size_t kLength = 4096;
	/// Measurements per class, before the crop.
	constexpr std::size_t kSamplesPerClass = 20000;
	/// Calls per measurement, so that one measurement lasts longer than the clock resolution.
	constexpr std::size_t kCallsPerSample = 8;
	/// |t| above this value is taken as evidence of a timing dependence (dudect convention).
	constexpr double kThreshold = 4.5;

	/// Comparison that stops at the first difference. Used only as the positive control.
	bool naiveEqual(const void* a, const void* b, std::size_t n) noexcept
	{
		const auto* p = static_cast<const unsigned char*>(a);
		const auto* q = static_cast<const unsigned char*>(b);
		for (std::size_t i = 0; i < n; ++i)
		{
			if (p[i] != q[i])
				return false;
		}
		return true;
	}

	/// True when the environment asks for the timing test with `TK4CPP_JWT_TIMING=1`.
	bool timingRequested()
	{
		const char* value = std::getenv("TK4CPP_JWT_TIMING");
		return value != nullptr && std::string(value) == "1";
	}

	/// Keeps the compiler from removing the compared results.
	volatile std::uint64_t g_sink = 0;

	/// Mean of a sample.
	double mean(const std::vector<double>& v)
	{
		double sum = 0.0;
		for (const double d : v)
			sum += d;
		return sum / static_cast<double>(v.size());
	}

	/// Unbiased sample variance of a sample with known mean.
	double variance(const std::vector<double>& v, double m)
	{
		double sum = 0.0;
		for (const double d : v)
			sum += (d - m) * (d - m);
		return sum / static_cast<double>(v.size() - 1);
	}

	/// Welch's t statistic for two samples with unequal variances.
	double welchT(const std::vector<double>& x, const std::vector<double>& y)
	{
		const double mx = mean(x);
		const double my = mean(y);
		const double vx = variance(x, mx);
		const double vy = variance(y, my);
		return (mx - my) / std::sqrt(vx / static_cast<double>(x.size()) + vy / static_cast<double>(y.size()));
	}

	/// Value at fraction @p q (0 to 1) of the sorted sample.
	double quantile(std::vector<double> v, double q)
	{
		std::sort(v.begin(), v.end());
		const auto index = static_cast<std::size_t>(q * static_cast<double>(v.size() - 1));
		return v[index];
	}

	/**
	 * @brief Runs the two-class leakage test on @p compare and returns the t statistic.
	 * @details
	 * Class 0 compares a buffer with a copy that differs in its first byte. Class 1 compares it with a copy that
	 * differs in its last byte. A comparison that stops at the first difference takes much longer in class 1, so
	 * its t statistic is large. A constant-time comparison takes the same time in both classes. The classes are
	 * drawn at random, so slow drift of the machine affects both alike. Samples above the 99th percentile of all
	 * measurements are cropped, as dudect does, to limit the effect of interrupts.
	 * @param compare The comparison to measure.
	 * @return Welch's t statistic of class 0 against class 1.
	 */
	double leakageT(CompareFn compare)
	{
		std::mt19937_64 rng(0x5eedcafeULL);
		std::vector<unsigned char> base(kLength);
		for (auto& b : base)
			b = static_cast<unsigned char>(rng());

		std::vector<unsigned char> firstDiffers = base;
		firstDiffers[0] ^= 0x01;
		std::vector<unsigned char> lastDiffers = base;
		lastDiffers[kLength - 1] ^= 0x01;

		std::vector<double> t0;
		std::vector<double> t1;
		t0.reserve(kSamplesPerClass);
		t1.reserve(kSamplesPerClass);

		while (t0.size() < kSamplesPerClass || t1.size() < kSamplesPerClass)
		{
			bool useLast = (rng() & 1) != 0;
			if (useLast && t1.size() >= kSamplesPerClass)
				useLast = false;
			if (!useLast && t0.size() >= kSamplesPerClass)
				useLast = true;

			const unsigned char* other = useLast ? lastDiffers.data() : firstDiffers.data();

			const auto start = std::chrono::steady_clock::now();
			std::uint64_t accepted = 0;
			for (std::size_t k = 0; k < kCallsPerSample; ++k)
				accepted += compare(base.data(), other, kLength) ? 1u : 0u;
			const auto stop = std::chrono::steady_clock::now();
			g_sink = g_sink + accepted;

			const double ns = std::chrono::duration<double, std::nano>(stop - start).count();
			(useLast ? t1 : t0).push_back(ns);
		}

		std::vector<double> all;
		all.reserve(t0.size() + t1.size());
		all.insert(all.end(), t0.begin(), t0.end());
		all.insert(all.end(), t1.begin(), t1.end());
		const double cut = quantile(all, 0.99);
		std::erase_if(t0, [cut](double v) { return v > cut; });
		std::erase_if(t1, [cut](double v) { return v > cut; });

		return welchT(t0, t1);
	}
}

TEST(JWTTiming, ConstantTimeCompareHasNoFirstVersusLastDifferenceLeak)
{
	if (!timingRequested())
		GTEST_SKIP() << "timing test is off; set TK4CPP_JWT_TIMING=1 to run it on a quiet machine";

	const double t = leakageT(&TK4CPP::JWT::detail::constantTimeEqual);
	RecordProperty("welch_t", std::to_string(t));
	EXPECT_LT(std::fabs(t), kThreshold)
		<< "t = " << t << ": the comparison time depends on the position of the first difference";
}

TEST(JWTTiming, PositiveControlNaiveCompareIsDetected)
{
	if (!timingRequested())
		GTEST_SKIP() << "timing test is off; set TK4CPP_JWT_TIMING=1 to run it on a quiet machine";

	const double t = leakageT(&naiveEqual);
	RecordProperty("welch_t", std::to_string(t));
	EXPECT_GT(std::fabs(t), kThreshold)
		<< "positive control failed: t = " << t << ", the harness does not see a leak it must see";
}
