/**
 * @file Io.h
 * @brief Stream, file and folder support shared by all TK4CPP::Encode codecs.
 *
 * A codec (Base64, UrlEncoding) gains the whole I/O surface by deriving from
 * StreamCodec<Derived>. The derived class only has to provide:
 *
 *  - `Derived::Encoder` with `void update(std::span<const std::byte>, std::string&)` and `void finish(std::string&)`;
 *  - `Derived::Decoder` with `std::expected<void, Error> update(std::string_view, std::string&)` and
 *    `std::expected<void, Error> finish(std::string&)`;
 *  - `makeEncoder() const`, `makeDecoder() const` and `static defaultFileSuffix()`.
 *
 * Both `update()` functions *append* to the output string, which is only a byte
 * container here (it may hold arbitrary binary data).
 *
 * @par Class relations
 * @dot
 * digraph Codecs {
 *   rankdir=BT;
 *   node [shape=box, fontsize=10];
 *   SC  [label="StreamCodec<Derived> (CRTP mixin)"];
 *   B64 [label="Base64"];
 *   URL [label="UrlEncoding"];
 *   BE  [label="Base64::Encoder"];
 *   BD  [label="Base64::Decoder"];
 *   UE  [label="UrlEncoding::Encoder"];
 *   UD  [label="UrlEncoding::Decoder"];
 *   ES  [label="detail::EncodeStep (type-erased)"];
 *   DS  [label="detail::DecodeStep (type-erased)"];
 *   B64 -> SC [label="public, Derived = Base64"];
 *   URL -> SC [label="public, Derived = UrlEncoding"];
 *   B64 -> BE [label="makeEncoder()"];
 *   B64 -> BD [label="makeDecoder()"];
 *   URL -> UE [label="makeEncoder()"];
 *   URL -> UD [label="makeDecoder()"];
 *   SC  -> ES [label="encoderFactory() wraps a fresh Encoder"];
 *   SC  -> DS [label="decoderFactory() wraps a fresh Decoder"];
 * }
 * @enddot
 *
 * @note All file and folder operations are implemented with `std::filesystem`.
 */
#pragma once

#include <TK4CPP/Encode/Error.h>

#include <concepts>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace TK4CPP::Encode {

/**
 * @brief Contiguous range of single-byte elements, usable as binary input.
 *
 * Accepts `std::vector<std::uint8_t>`, `std::array<char, N>`, `std::span<const std::byte>`, ...
 * It deliberately rejects raw arrays (a string literal would include its terminating NUL)
 * and anything convertible to `std::string_view` (those use the text overloads).
 *
 * @tparam R Candidate type, tested as `const R&` with cv-qualifiers and references removed where the
 *           definition says so.
 * @par Requirements
 * `R` must be a contiguous, sized range whose element type is `char`, `signed char`,
 * `unsigned char` or `std::byte` (cv-qualifiers ignored).
 */
template <class R>
concept ByteRange =
    std::ranges::contiguous_range<R> && std::ranges::sized_range<R> &&
    !std::is_array_v<std::remove_cvref_t<R>> &&
    !std::convertible_to<const std::remove_cvref_t<R>&, std::string_view> &&
    (std::same_as<std::remove_cv_t<std::ranges::range_value_t<R>>, char> ||
     std::same_as<std::remove_cv_t<std::ranges::range_value_t<R>>, signed char> ||
     std::same_as<std::remove_cv_t<std::ranges::range_value_t<R>>, unsigned char> ||
     std::same_as<std::remove_cv_t<std::ranges::range_value_t<R>>, std::byte>);

/**
 * @brief Views a ByteRange as a span of const bytes (no copy).
 *
 * The result is `std::as_bytes(std::span{data, size})`: the same bytes, reinterpreted.
 * @tparam R A ByteRange type.
 * @param range Any ByteRange.
 * @return A non-owning view of the range's storage. It is valid only while `range`
 *         is alive and unchanged.
 * @note Does not throw; an empty range yields an empty span.
 */
template <ByteRange R>
[[nodiscard]] std::span<const std::byte> asBytes(const R& range) noexcept {
    return std::as_bytes(std::span{std::ranges::data(range), std::ranges::size(range)});
}

/**
 * @brief Options for single-file operations.
 *
 * Used by StreamCodec::encodeFile() and StreamCodec::decodeFile().
 */
struct FileOptions {
    bool overwrite{true};          ///< If false, fail when the output file already exists.
    bool createDirectories{true};  ///< Create missing parent directories of the output file.
};

/**
 * @brief Options for folder operations.
 *
 * Used by StreamCodec::encodeFolder() and StreamCodec::decodeFolder().
 * @par Defaults
 * Recursive, overwriting, not stopping at the first error, and using the codec's
 * defaultFileSuffix().
 */
struct FolderOptions {
    bool recursive{true};                  ///< Descend into sub-folders (the tree is mirrored in the output folder).
    bool overwrite{true};                  ///< If false, existing output files are reported as failures.
    bool stopOnError{false};               ///< Stop at the first failing file instead of processing all of them.
    std::optional<std::string> suffix{};   ///< Suffix appended on encode and required/stripped on decode.
                                           ///< Defaults to the codec's defaultFileSuffix().
                                           ///< An explicitly empty suffix appends nothing on encode and makes every file
                                           ///< a skipped one on decode.
};

/**
 * @brief Outcome for one file processed by a folder operation.
 */
struct FolderEntry {
    std::filesystem::path       source; ///< Input file.
    std::filesystem::path       target; ///< Output file.
    std::expected<void, Error>  result; ///< Success or the reason of the failure.
};

/**
 * @brief Summary of a folder operation.
 *
 * Invariant: `succeeded + failed` equals the number of entries; files counted as
 * `skipped` have no entry.
 */
struct FolderReport {
    std::vector<FolderEntry> entries;   ///< One element per processed file, sorted by source path.
    std::size_t succeeded{0};           ///< Number of files processed successfully.
    std::size_t failed{0};              ///< Number of files that failed.
    std::size_t skipped{0};             ///< Files ignored (decode: name without the suffix; files inside the output folder).

    /**
     * @brief True when no file failed.
     * @return `failed == 0`. An empty or fully skipped folder is `ok()`.
     */
    [[nodiscard]] bool ok() const noexcept { return failed == 0; }
};

/**
 * @namespace TK4CPP::Encode::detail
 * @brief Implementation helpers of StreamCodec: type-erased steps, stream, file and folder routines.
 * @note Not part of the public API; names and signatures may change without notice.
 */
namespace detail {

/**
 * @brief Type-erased incremental encoder.
 * @note Implementation detail of StreamCodec; not part of the public API.
 */
struct EncodeStep {
    /// Forwards to `Encoder::update`.
    std::function<void(std::span<const std::byte>, std::string&)> update;
    /// Forwards to `Encoder::finish`.
    std::function<void(std::string&)>                              finish;
};

/**
 * @brief Type-erased incremental decoder.
 * @note Implementation detail of StreamCodec; not part of the public API.
 */
struct DecodeStep {
    /// Forwards to `Decoder::update`.
    std::function<std::expected<void, Error>(std::string_view, std::string&)> update;
    /// Forwards to `Decoder::finish`.
    std::function<std::expected<void, Error>(std::string&)>                    finish;
};

/** @brief Factory producing a fresh EncodeStep for every operation. */
using EncodeFactory = std::function<EncodeStep()>;
/** @brief Factory producing a fresh DecodeStep for every operation. */
using DecodeFactory = std::function<DecodeStep()>;

/**
 * @brief Encodes everything readable from a binary stream.
 *
 * Implementation of StreamCodec::encodeStream(); see that function for the contract.
 * Argument `factory`: Creates the encoder used for this run.
 * Argument `in`: Source stream, read until EOF.
 * Argument `out`: Destination stream; flushed before returning.
 * @return Success, or Error with ErrorCode::IoError on read or write failure.
 * @note Implementation detail; not part of the public API.
 */
std::expected<void, Error> encodeStream(const EncodeFactory&, std::istream&, std::ostream&);

/**
 * @brief Decodes everything readable from a text stream.
 *
 * Implementation of StreamCodec::decodeStream(); see that function for the contract.
 * Argument `factory`: Creates the decoder used for this run.
 * Argument `in`: Source stream with encoded text, read until EOF.
 * Argument `out`: Destination stream receiving the decoded bytes.
 * @return Success, the decoding Error (offset relative to the start of `in`), or an IoError.
 * @note Implementation detail; not part of the public API.
 */
std::expected<void, Error> decodeStream(const DecodeFactory&, std::istream&, std::ostream&);

/**
 * @brief Encodes a file into another file through a temporary file.
 *
 * Implementation of StreamCodec::encodeFile().
 * Argument `factory`: Creates the encoder.
 * Argument `input`: Existing regular file to read.
 * Argument `output`: Destination path.
 * Argument `options`: Overwrite and directory-creation policy.
 * @return Success, or an IoError describing the failed step.
 * @note Implementation detail; not part of the public API.
 */
std::expected<void, Error> encodeFile(const EncodeFactory&, const std::filesystem::path&,
                                      const std::filesystem::path&, const FileOptions&);

/**
 * @brief Decodes a file into another file through a temporary file.
 *
 * Implementation of StreamCodec::decodeFile().
 * Argument `factory`: Creates the decoder.
 * Argument `input`: Existing regular file to read.
 * Argument `output`: Destination path.
 * Argument `options`: Overwrite and directory-creation policy.
 * @return Success, a decoding Error, or an IoError.
 * @note Implementation detail; not part of the public API.
 */
std::expected<void, Error> decodeFile(const DecodeFactory&, const std::filesystem::path&,
                                      const std::filesystem::path&, const FileOptions&);

/**
 * @brief Encodes a file and returns the text.
 * Argument `factory`: Creates the encoder.
 * Argument `input`: Existing regular file to read.
 * @return The encoded text, or an IoError or encoding Error.
 * @note Implementation detail; not part of the public API.
 */
std::expected<std::string, Error> encodeFileToString(const EncodeFactory&, const std::filesystem::path&);

/**
 * @brief Decodes a file and returns the raw bytes as a string.
 * Argument `factory`: Creates the decoder.
 * Argument `input`: Existing regular file to read.
 * @return The decoded bytes, or a decoding Error or IoError.
 * @note Implementation detail; not part of the public API.
 */
std::expected<std::string, Error> decodeFileToString(const DecodeFactory&, const std::filesystem::path&);

/**
 * @brief Encodes every regular file of a folder into a mirrored folder.
 *
 * Implementation of StreamCodec::encodeFolder().
 * Argument `factory`: Creates the encoder for each file.
 * Argument `inputDir`: Folder to read.
 * Argument `outputDir`: Folder to write.
 * Argument `options`: Recursion, overwrite, stop and suffix policy.
 * Argument `defaultSuffix`: Suffix used when `options.suffix` is not set.
 * @return The per-file report, or an IoError if the folder cannot be read.
 * @note Implementation detail; not part of the public API.
 */
std::expected<FolderReport, Error> encodeFolder(const EncodeFactory&, const std::filesystem::path&,
                                                const std::filesystem::path&, const FolderOptions&,
                                                std::string_view defaultSuffix);

/**
 * @brief Decodes every suffixed regular file of a folder into a mirrored folder.
 *
 * Implementation of StreamCodec::decodeFolder().
 * Argument `factory`: Creates the decoder for each file.
 * Argument `inputDir`: Folder to read.
 * Argument `outputDir`: Folder to write.
 * Argument `options`: Recursion, overwrite, stop and suffix policy.
 * Argument `defaultSuffix`: Suffix used when `options.suffix` is not set.
 * @return The per-file report, or an IoError if the folder cannot be read.
 * @note Implementation detail; not part of the public API.
 */
std::expected<FolderReport, Error> decodeFolder(const DecodeFactory&, const std::filesystem::path&,
                                                const std::filesystem::path&, const FolderOptions&,
                                                std::string_view defaultSuffix);

} // namespace detail

/**
 * @brief CRTP mixin that adds stream, file and folder operations to a codec.
 *
 * Each operation asks the derived object for a fresh Encoder or Decoder through
 * `makeEncoder()` / `makeDecoder()` and drives it with the generic routines in
 * `Io.cpp`. Every call therefore starts with a clean codec state, and the mixin
 * itself keeps no state.
 *
 * @tparam Derived The codec class (see the file documentation for its requirements).
 *
 * @par Algorithm (stream encode)
 * -# Create a fresh encoder through the factory.
 * -# Read the input in chunks of at most 64 KiB (`kChunkSize`).
 * -# For each chunk, call `update()` and write the appended characters to the output, then clear the buffer.
 * -# At end of input, call `finish()`, write the remaining characters and flush the output.
 *
 * @par Algorithm (stream decode)
 * -# Create a fresh decoder through the factory.
 * -# Read the input in chunks of at most 64 KiB.
 * -# For each chunk, call `update()`. On error, return it immediately: the bytes
 *    produced by the failing chunk are discarded, bytes of earlier chunks have
 *    already been written.
 * -# At end of input, call `finish()` (final validation), write the remaining bytes and flush.
 *
 * @par Complexity
 * O(n) time for n input bytes. Memory is bounded by the 64 KiB read buffer plus
 * one output buffer per chunk; the file and folder functions add no per-byte storage.
 *
 * @par References
 * [RFC 4648](https://www.rfc-editor.org/rfc/rfc4648), [RFC 3986](https://www.rfc-editor.org/rfc/rfc3986).
 */
template <class Derived>
class StreamCodec {
public:
    /**
     * @brief Encodes everything readable from a binary stream.
     *
     * Memory use is bounded (64 KiB chunks), so arbitrarily large inputs are fine.
     * The streams are not closed; the output is flushed.
     *
     * @param in  Source stream (read until EOF).
     * @param out Destination stream.
     * @return Success, or an Error with ErrorCode::IoError if reading or writing failed.
     * @post On success, all encoded characters (including padding) have been written to `out`
     *       and `out.flush()` succeeded.
     * @warning A write failure reported after the input was fully consumed (the final flush)
     *          carries position 0, not the input length.
     */
    [[nodiscard]] std::expected<void, Error> encodeStream(std::istream& in, std::ostream& out) const {
        return detail::encodeStream(encoderFactory(), in, out);
    }

    /**
     * @brief Decodes everything readable from a text stream.
     *
     * @param in  Source stream with encoded text (read until EOF).
     * @param out Destination stream receiving the raw decoded bytes.
     * @return Success, or the decoding Error (offset relative to the start of the stream) or an I/O Error.
     * @post On success, every decoded byte has been written to `out` and `out.flush()` succeeded.
     * @note Failures are reported through the return value. Memory allocation failures are
     *       not caught here and may propagate as `std::bad_alloc`.
     */
    [[nodiscard]] std::expected<void, Error> decodeStream(std::istream& in, std::ostream& out) const {
        return detail::decodeStream(decoderFactory(), in, out);
    }

    /**
     * @brief Encodes a file into another file.
     *
     * The output is written to `<output>.tk4tmp` and renamed on success, so a failure
     * never leaves a truncated output nor destroys an existing one.
     * Input and output must not be the same file.
     *
     * @param input   File to read.
     * @param output  File to create.
     * @param options Overwrite / directory creation policy.
     * @return Success, or an IoError when the input is not a regular file, the output
     *         exists and overwriting is off, input and output are the same file, the
     *         output folder cannot be created, a file cannot be opened, read, written
     *         or renamed.
     * @pre `input` names an existing regular file.
     * @post On failure the temporary file `<output>.tk4tmp` has been removed (best effort)
     *       and an existing `output` is unchanged.
     * @warning A pre-existing file named `<output>.tk4tmp` is overwritten without a check.
     */
    [[nodiscard]] std::expected<void, Error> encodeFile(const std::filesystem::path& input,
                                                        const std::filesystem::path& output,
                                                        const FileOptions& options = {}) const {
        return detail::encodeFile(encoderFactory(), input, output, options);
    }

    /**
     * @brief Decodes a file into another file.
     * @copydetails encodeFile
     * @return Success, a decoding Error (position relative to the start of the input file), or an IoError.
     */
    [[nodiscard]] std::expected<void, Error> decodeFile(const std::filesystem::path& input,
                                                        const std::filesystem::path& output,
                                                        const FileOptions& options = {}) const {
        return detail::decodeFile(decoderFactory(), input, output, options);
    }

    /**
     * @brief Encodes a file and returns the text.
     *
     * @param input File to read; must be a regular file.
     * @return The encoded text, or an IoError (input missing or unreadable).
     * @warning The whole result is held in memory; use encodeFile() for large files.
     */
    [[nodiscard]] std::expected<std::string, Error> encodeFileToString(const std::filesystem::path& input) const {
        return detail::encodeFileToString(encoderFactory(), input);
    }

    /**
     * @brief Decodes a file and returns the raw bytes as a string.
     *
     * @param input File with encoded text; must be a regular file.
     * @return The decoded bytes, or a decoding Error (offset relative to the file start) or an IoError.
     * @warning The whole result is held in memory; use decodeFile() for large files.
     */
    [[nodiscard]] std::expected<std::string, Error> decodeFileToString(const std::filesystem::path& input) const {
        return detail::decodeFileToString(decoderFactory(), input);
    }

    /**
     * @brief Decodes a file and returns the bytes.
     *
     * Implemented as decodeFileToString() followed by a copy into a `std::vector<std::byte>`.
     * @copydetails decodeFileToString
     * @return The decoded bytes as a vector, or the same errors as decodeFileToString().
     */
    [[nodiscard]] std::expected<std::vector<std::byte>, Error> decodeFileToBytes(const std::filesystem::path& input) const {
        auto text = decodeFileToString(input);
        if (!text) {
            return std::unexpected(std::move(text.error()));
        }
        const auto bytes = std::as_bytes(std::span{text->data(), text->size()});
        return std::vector<std::byte>(bytes.begin(), bytes.end());
    }

    /**
     * @brief Encodes every regular file of a folder into a mirrored folder.
     *
     * Each `dir/a/b.txt` becomes `output/a/b.txt<suffix>`. The list of files is
     * collected before processing starts, so an output folder located inside the
     * input folder is never re-read. Per-file failures do not abort the run
     * (unless FolderOptions::stopOnError); they are listed in the report.
     *
     * @par Algorithm
     * -# Resolve the suffix: `options.suffix` if set, otherwise `Derived::defaultFileSuffix()`.
     * -# Fail if `inputDir` is not a directory.
     * -# Collect every regular file (recursively when `options.recursive`), any iteration error aborts the call.
     * -# Sort the list by path.
     * -# Compute canonical forms; if the output folder lies strictly inside the input folder,
     *    skip every source that is already inside the output folder (counted as skipped).
     * -# For each file, the target is `outputDir / relative + suffix`; encode it with
     *    transformFile semantics (overwrite and directory creation as set in options).
     * -# Count success or failure; stop after the first failure when `stopOnError` is set.
     *
     * @par Complexity
     * O(F log F) for F files (sorting), plus the cost of encoding all bytes, O(n) overall.
     *
     * @param inputDir  Existing folder to read.
     * @param outputDir Folder to write (created if missing).
     * @param options   Recursion, overwrite and suffix policy.
     * @return The per-file report, or an Error if the input folder cannot be read at all.
     * @post `entries` holds one element per processed file in source-path order; with
     *       `stopOnError` the list ends at the first failure.
     */
    [[nodiscard]] std::expected<FolderReport, Error> encodeFolder(const std::filesystem::path& inputDir,
                                                                  const std::filesystem::path& outputDir,
                                                                  const FolderOptions& options = {}) const {
        return detail::encodeFolder(encoderFactory(), inputDir, outputDir, options, Derived::defaultFileSuffix());
    }

    /**
     * @brief Decodes every file ending with the suffix of a folder into a mirrored folder.
     *
     * `dir/a/b.txt<suffix>` becomes `output/a/b.txt`. Files that do not end with the
     * suffix are counted as skipped. A file whose name is exactly the suffix is also
     * skipped, since the stripped name would be empty.
     *
     * @copydetails encodeFolder
     */
    [[nodiscard]] std::expected<FolderReport, Error> decodeFolder(const std::filesystem::path& inputDir,
                                                                  const std::filesystem::path& outputDir,
                                                                  const FolderOptions& options = {}) const {
        return detail::decodeFolder(decoderFactory(), inputDir, outputDir, options, Derived::defaultFileSuffix());
    }

private:
    /**
     * @brief Builds an EncodeFactory that captures a copy of the derived codec.
     *
     * Each produced EncodeStep owns a `std::shared_ptr` to a fresh `Derived::Encoder`
     * created by `makeEncoder()`.
     * @return The factory.
     */
    [[nodiscard]] detail::EncodeFactory encoderFactory() const {
        return [self = static_cast<const Derived&>(*this)]() {
            auto encoder = std::make_shared<typename Derived::Encoder>(self.makeEncoder());
            return detail::EncodeStep{
                [encoder](std::span<const std::byte> data, std::string& out) { encoder->update(data, out); },
                [encoder](std::string& out) { encoder->finish(out); }};
        };
    }

    /**
     * @brief Builds a DecodeFactory that captures a copy of the derived codec.
     *
     * Each produced DecodeStep owns a `std::shared_ptr` to a fresh `Derived::Decoder`
     * created by `makeDecoder()`.
     * @return The factory.
     */
    [[nodiscard]] detail::DecodeFactory decoderFactory() const {
        return [self = static_cast<const Derived&>(*this)]() {
            auto decoder = std::make_shared<typename Derived::Decoder>(self.makeDecoder());
            return detail::DecodeStep{
                [decoder](std::string_view text, std::string& out) { return decoder->update(text, out); },
                [decoder](std::string& out) { return decoder->finish(out); }};
        };
    }
};

} // namespace TK4CPP::Encode
