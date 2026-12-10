/**
 * @file UUIDHandler.cpp
 * @brief Implementation of the RFC 9562 UUID generators.
 * @details Byte-level helpers are in an anonymous namespace. Versions 6 and 7 keep their ordering state in file-scope
 *          variables guarded by g_stateMutex. The layouts and the algorithms are described in UUIDHandler.h.
 */

#include "TK4CPP/Utility/UUIDHandler.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <random>
#include <stdexcept>
#include <string>

#if defined(TK4CPP_UTILITY_WITH_CRYPTO)
#include "TK4CPP/Crypto/Random.h"
#endif

using namespace TK4CPP;
using namespace TK4CPP::Utility;

namespace
{
	/// Sixteen octets of a UUID in network (big-endian) order.
	using Bytes = std::array<std::uint8_t, 16>;

	/**
	 * @brief Fills out[from, to) with random octets.
	 * @details With TK4CPP_UTILITY_WITH_CRYPTO defined the octets come from TK4CPP::Crypto::randomBytes().
	 *          Otherwise they come from a thread-local std::random_device, four octets per 32-bit word, least
	 *          significant octet first.
	 * @param out  Octet array to fill.
	 * @param from First index to write (inclusive).
	 * @param to   One past the last index to write.
	 */
	void fillRandom(Bytes& out, std::size_t from, std::size_t to)
	{
#if defined(TK4CPP_UTILITY_WITH_CRYPTO)
		// Module built with TK4CPP::Crypto: octets come from OpenSSL RAND_bytes through randomBytes().
		auto bytes = TK4CPP::Crypto::randomBytes(to - from);
		if (!bytes)
			throw std::runtime_error("UUID random source failed: " + bytes.error().message);
		for (std::size_t i = from; i < to; ++i)
			out[i] = std::to_integer<std::uint8_t>((*bytes)[i - from]);
#else
		// Module built without Crypto: 32-bit words from a thread-local std::random_device.
		static thread_local std::random_device rd;
		std::size_t i = from;
		while (i < to) {
			std::uint32_t word = rd();
			for (int b = 0; b < 4 && i < to; ++b, word >>= 8)
				out[i++] = static_cast<std::uint8_t>(word & 0xFFu);
		}
#endif
	}

	/**
	 * @brief Sets the 4-bit version in octet 6 and the RFC variant (10xx) in octet 8.
	 * @details Octet 6 keeps its low nibble, which holds timestamp or random bits, and receives the version in
	 *          its high nibble. Octet 8 keeps its low six bits and receives the variant 10 in its two high bits.
	 * @param b       Octet array to modify.
	 * @param version Version number 0..15.
	 */
	void setVersionAndVariant(Bytes& b, std::uint8_t version)
	{
		b[6] = static_cast<std::uint8_t>((b[6] & 0x0Fu) | (version << 4));
		b[8] = static_cast<std::uint8_t>((b[8] & 0x3Fu) | 0x80u);
	}

	/**
	 * @brief Formats the octets as the canonical 36-character lower-case UUID string.
	 * @details Two hex digits per octet, with a dash inserted before octets 4, 6, 8 and 10.
	 * @param b Octets to format.
	 * @return The UUID text.
	 */
	std::string toString(const Bytes& b)
	{
		static constexpr char hex[] = "0123456789abcdef";
		std::string s;
		s.reserve(36);
		for (std::size_t i = 0; i < b.size(); ++i) {
			if (i == 4 || i == 6 || i == 8 || i == 10)
				s.push_back('-');
			s.push_back(hex[b[i] >> 4]);
			s.push_back(hex[b[i] & 0x0Fu]);
		}
		return s;
	}

	/// Guards the three state variables below; taken by Generate_V6() and Generate_V7() only.
	std::mutex g_stateMutex;
	/// Last 100 ns tick value issued by Generate_V6(), counted from the Gregorian epoch.
	std::uint64_t g_lastV6Ticks = 0;   // 100 ns ticks since 1582-10-15
	/// Millisecond value of the last version 7 UUID, Unix epoch.
	std::uint64_t g_lastV7Millis = 0;  // ms since the Unix epoch
	/// Per-millisecond counter of version 7, 12 bits used.
	std::uint16_t g_v7Counter = 0;     // 12-bit counter used within the same millisecond
}

/**
 * @brief Generate a version 4 UUID; see UUIDHandler.h for the algorithm.
 * @return 36-character lower-case UUID text.
 */
std::string UUIDHandler::Generate_V4()
{
	Bytes b{};
	fillRandom(b, 0, 16);
	setVersionAndVariant(b, 4);
	return toString(b);
}

/**
 * @brief Generate a version 6 UUID; see UUIDHandler.h for the layout and the monotonicity rule.
 * @details The clock is read before the mutex is taken. Inside the mutex the value is raised to at least one tick
 *          above the last value issued, so the sequence is strictly increasing in this process.
 * @return 36-character lower-case UUID text.
 */
std::string UUIDHandler::Generate_V6()
{
	using namespace std::chrono;
	// Offset between the Gregorian epoch (1582-10-15) and the Unix epoch, in 100 ns ticks.
	constexpr std::uint64_t gregorianToUnix = 0x01B21DD213814000ULL;

	std::uint64_t ticks;
	{
		const auto now = system_clock::now().time_since_epoch();
		const std::uint64_t unixTicks = static_cast<std::uint64_t>(duration_cast<nanoseconds>(now).count() / 100);
		std::lock_guard<std::mutex> lock(g_stateMutex);
		ticks = unixTicks + gregorianToUnix;
		if (ticks <= g_lastV6Ticks)
			ticks = g_lastV6Ticks + 1;
		g_lastV6Ticks = ticks;
	}

	Bytes b{};
	fillRandom(b, 8, 16);                                   // clock_seq + node
	b[10] = static_cast<std::uint8_t>(b[10] | 0x01u);       // node multicast bit (first node octet = byte 10)

	// time_high (32) | time_mid (16) | version (4) + time_low (12)
	b[0] = static_cast<std::uint8_t>(ticks >> 52);
	b[1] = static_cast<std::uint8_t>(ticks >> 44);
	b[2] = static_cast<std::uint8_t>(ticks >> 36);
	b[3] = static_cast<std::uint8_t>(ticks >> 28);
	b[4] = static_cast<std::uint8_t>(ticks >> 20);
	b[5] = static_cast<std::uint8_t>(ticks >> 12);
	b[6] = static_cast<std::uint8_t>((ticks >> 8) & 0x0Fu);
	b[7] = static_cast<std::uint8_t>(ticks);
	setVersionAndVariant(b, 6);
	return toString(b);
}

/**
 * @brief Generate a version 7 UUID; see UUIDHandler.h for the layout and the counter rule.
 * @details The counter and the millisecond value are updated under the mutex. A repeated millisecond increments
 *          the counter. When the counter overflows 4095, the generator borrows the next millisecond.
 * @return 36-character lower-case UUID text.
 */
std::string UUIDHandler::Generate_V7()
{
	using namespace std::chrono;

	std::uint64_t millis;
	std::uint16_t counter;
	{
		const auto now = system_clock::now().time_since_epoch();
		std::uint64_t current = static_cast<std::uint64_t>(duration_cast<milliseconds>(now).count());
		std::lock_guard<std::mutex> lock(g_stateMutex);
		if (current > g_lastV7Millis) {
			g_lastV7Millis = current;
			g_v7Counter = 0;
		} else if (++g_v7Counter > 0x0FFF) {
			// Counter exhausted inside the same millisecond (or the clock went back): borrow the next one.
			++g_lastV7Millis;
			g_v7Counter = 0;
		}
		millis = g_lastV7Millis;
		counter = g_v7Counter;
	}

	Bytes b{};
	fillRandom(b, 8, 16);
	b[0] = static_cast<std::uint8_t>(millis >> 40);
	b[1] = static_cast<std::uint8_t>(millis >> 32);
	b[2] = static_cast<std::uint8_t>(millis >> 24);
	b[3] = static_cast<std::uint8_t>(millis >> 16);
	b[4] = static_cast<std::uint8_t>(millis >> 8);
	b[5] = static_cast<std::uint8_t>(millis);
	b[6] = static_cast<std::uint8_t>(counter >> 8);   // rand_a holds the monotonic counter
	b[7] = static_cast<std::uint8_t>(counter);
	setVersionAndVariant(b, 7);
	return toString(b);
}
