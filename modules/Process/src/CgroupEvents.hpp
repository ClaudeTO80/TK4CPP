/**
 * @file CgroupEvents.hpp
 * @brief Parser for the flat-keyed cgroup v2 files that Process reads (memory.events).
 * @details Private to the Process module. Platform-neutral on purpose, so that its tests run on every host,
 *          including hosts without cgroup v2. The format is one "key value" pair per line.
 */
#ifndef TK4CPP_PROCESS_CGROUP_EVENTS_HPP
#define TK4CPP_PROCESS_CGROUP_EVENTS_HPP

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <system_error>

namespace TK4CPP::Process::detail {

/**
 * @brief Returns the value of one key in a flat-keyed cgroup file.
 * @param text Full content of the file, for example memory.events.
 * @param key Key to look for. Matched exactly: "oom" does not match "oom_kill".
 * @return The unsigned value on the line that starts with @p key and a space, or std::nullopt when the key is
 *         missing or its value is not an unsigned integer.
 */
inline std::optional<std::uint64_t> cgroup_event_count(std::string_view text, std::string_view key) {
    while (!text.empty()) {
        const std::size_t eol = text.find('\n');
        std::string_view line = text.substr(0, eol);
        text = eol == std::string_view::npos ? std::string_view{} : text.substr(eol + 1);
        if (line.size() <= key.size() || line.compare(0, key.size(), key) != 0 || line[key.size()] != ' ')
            continue;
        const std::string_view value = line.substr(key.size() + 1);
        std::uint64_t n = 0;
        const auto [ptr, ec] = std::from_chars(value.data(), value.data() + value.size(), n);
        if (ec != std::errc{} || ptr == value.data()) return std::nullopt;
        return n;
    }
    return std::nullopt;
}

} // namespace TK4CPP::Process::detail

#endif // TK4CPP_PROCESS_CGROUP_EVENTS_HPP
