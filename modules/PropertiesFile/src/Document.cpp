/**
 * @file Document.cpp
 * @brief Implementation of TK4CPP::PropertiesFile::Document: parsing, serialization, file I/O and editing.
 */
#include "TK4CPP/PropertiesFile/Document.h"

#include "Codec.h"

#include <format>
#include <fstream>
#include <iterator>
#include <system_error>

namespace TK4CPP::PropertiesFile {

namespace {

/// One physical line: its content without the terminator, and the position after the terminator.
struct PhysicalLine {
    std::string_view content;
    std::size_t      next;
};

/// Read the physical line that starts at @p pos. Accepts LF, CRLF and a lone CR as terminators.
PhysicalLine readPhysical(std::string_view text, std::size_t pos) {
    const std::size_t end = text.find_first_of("\r\n", pos);
    if (end == std::string_view::npos)
        return {text.substr(pos), text.size()};
    std::size_t next = end + 1;
    if (text[end] == '\r' && next < text.size() && text[next] == '\n')
        ++next;
    return {text.substr(pos, end - pos), next};
}

/// Drop leading space, tab and form feed.
std::string_view ltrim(std::string_view s) noexcept {
    std::size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\f'))
        ++i;
    return s.substr(i);
}

/// The line terminator of the first line break in @p text; "\n" when there is none.
std::string detectLineEnding(std::string_view text) {
    const std::size_t p = text.find_first_of("\r\n");
    if (p == std::string_view::npos || text[p] == '\n')
        return "\n";
    return (p + 1 < text.size() && text[p + 1] == '\n') ? "\r\n" : "\r";
}

/// Number of consecutive backslashes at the end of @p s.
std::size_t trailingBackslashes(std::string_view s) noexcept {
    std::size_t n = 0;
    while (n < s.size() && s[s.size() - 1 - n] == '\\')
        ++n;
    return n;
}

} // namespace

// ================================================================
//  Parsing
// ================================================================

Result<Document> Document::parse(std::string_view text) {
    Document doc;

    constexpr std::string_view kUtf8Bom = "\xEF\xBB\xBF";
    if (text.starts_with(kUtf8Bom))
        text.remove_prefix(kUtf8Bom.size());
    doc.lineEnding_ = detectLineEnding(text);

    std::size_t pos    = 0;
    std::size_t lineNo = 0; // Number of physical lines consumed so far.

    while (pos < text.size()) {
        const PhysicalLine first = readPhysical(text, pos);
        const std::string_view head = ltrim(first.content);

        // Blank lines and comments are kept verbatim; a comment never continues.
        if (head.empty() || head.front() == '#' || head.front() == '!') {
            doc.elements_.push_back(Element{false, std::string(text.substr(pos, first.next - pos)), {}, {}, false});
            ++lineNo;
            pos = first.next;
            continue;
        }

        // Entry: join the physical lines of this logical line.
        std::string logical;
        std::size_t cur      = pos;
        std::size_t physical = 0;
        bool        more     = true;
        while (more) {
            const PhysicalLine pl = readPhysical(text, cur);
            std::string_view part = (physical == 0) ? pl.content : ltrim(pl.content);
            ++physical;
            more = (trailingBackslashes(part) % 2) == 1;
            if (more)
                part.remove_suffix(1); // The odd backslash is the continuation marker.
            logical.append(part);
            cur = pl.next;
            if (cur >= text.size())
                more = false;
        }

        std::string key;
        std::string value;
        if (auto split = detail::splitLogicalLine(logical, key, value); !split) {
            return std::unexpected(Error{ErrorCode::ParseError,
                                         std::format("line {}: {}", lineNo + 1, split.error())});
        }

        doc.elements_.push_back(Element{true, std::string(text.substr(pos, cur - pos)), key, value, false});
        doc.index_[key] = doc.elements_.size() - 1; // Last occurrence wins.
        lineNo += physical;
        pos = cur;
    }

    return doc;
}

Result<Document> Document::load(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return std::unexpected(Error{ErrorCode::IoError, "cannot open " + path.string()});

    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad())
        return std::unexpected(Error{ErrorCode::IoError, "cannot read " + path.string()});

    Result<Document> parsed = parse(text);
    if (!parsed)
        return std::unexpected(Error{parsed.error().code, path.string() + ": " + parsed.error().message});
    return parsed;
}

// ================================================================
//  Output
// ================================================================

std::string Document::serialize() const {
    std::string out;
    for (const Element& e : elements_) {
        if (!out.empty() && out.back() != '\n' && out.back() != '\r')
            out += lineEnding_;
        if (e.isEntry && e.modified) {
            out += detail::escapeKey(e.key);
            out += '=';
            out += detail::escapeValue(e.value);
            out += lineEnding_;
        } else {
            out += e.text;
        }
    }
    return out;
}

Result<void> Document::save(const std::filesystem::path& path) const {
    auto tmp = path;
    tmp += ".tmp";

    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out)
            return std::unexpected(Error{ErrorCode::IoError, "cannot create " + tmp.string()});
        const std::string text = serialize();
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.close();
        if (!out) {
            std::error_code ignored;
            std::filesystem::remove(tmp, ignored);
            return std::unexpected(Error{ErrorCode::IoError, "cannot write " + tmp.string()});
        }
    }

    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::error_code ignored;
        std::filesystem::remove(tmp, ignored);
        return std::unexpected(Error{ErrorCode::IoError, "cannot replace " + path.string() + ": " + ec.message()});
    }
    return {};
}

// ================================================================
//  Queries
// ================================================================

bool Document::contains(std::string_view key) const {
    return index_.contains(std::string(key));
}

std::optional<std::string> Document::get(std::string_view key) const {
    const auto it = index_.find(std::string(key));
    if (it == index_.end())
        return std::nullopt;
    return elements_[it->second].value;
}

std::string Document::getOr(std::string_view key, std::string fallback) const {
    if (auto value = get(key))
        return *value;
    return fallback;
}

std::vector<std::pair<std::string, std::string>> Document::entries() const {
    std::vector<std::pair<std::string, std::string>> result;
    result.reserve(index_.size());
    for (std::size_t i = 0; i < elements_.size(); ++i) {
        const Element& e = elements_[i];
        if (e.isEntry && index_.at(e.key) == i)
            result.emplace_back(e.key, e.value);
    }
    return result;
}

std::vector<std::string> Document::keys() const {
    std::vector<std::string> result;
    result.reserve(index_.size());
    for (auto& entry : entries())
        result.push_back(std::move(entry.first));
    return result;
}

std::size_t Document::size() const noexcept {
    return index_.size();
}

bool Document::empty() const noexcept {
    return index_.empty();
}

// ================================================================
//  Mutators
// ================================================================

Result<void> Document::set(std::string_view key, std::string_view value) {
    if (key.empty())
        return std::unexpected(Error{ErrorCode::InvalidKey, "key must not be empty"});
    assign(std::string(key), std::string(value));
    return {};
}

void Document::assign(std::string key, std::string value) {
    const auto it = index_.find(key);
    if (it != index_.end()) {
        Element& e = elements_[it->second];
        e.value    = std::move(value);
        e.modified = true;
        return;
    }
    elements_.push_back(Element{true, {}, key, std::move(value), true});
    index_.emplace(std::move(key), elements_.size() - 1);
}

bool Document::remove(std::string_view key) {
    if (!index_.contains(std::string(key)))
        return false;
    std::erase_if(elements_, [key](const Element& e) {
        return e.isEntry && std::string_view(e.key) == key;
    });
    rebuildIndex();
    return true;
}

void Document::clear() noexcept {
    elements_.clear();
    index_.clear();
}

void Document::merge(const Document& other, bool overwrite) {
    for (const auto& [key, value] : other.entries()) {
        if (overwrite || !contains(key))
            assign(key, value);
    }
}

void Document::rebuildIndex() {
    index_.clear();
    for (std::size_t i = 0; i < elements_.size(); ++i) {
        if (elements_[i].isEntry)
            index_[elements_[i].key] = i;
    }
}

} // namespace TK4CPP::PropertiesFile
