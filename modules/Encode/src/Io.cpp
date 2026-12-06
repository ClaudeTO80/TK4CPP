/**
 * @file Io.cpp
 * @brief Stream, file and folder processing shared by all TK4CPP::Encode codecs.
 *
 * The generic routines receive type-erased factories (see Io.h) and never see
 * the concrete codec. Every public entry point of StreamCodec ends up here.
 */
#include <TK4CPP/Encode/Io.h>

#include <algorithm>
#include <array>
#include <fstream>
#include <istream>
#include <ostream>
#include <sstream>
#include <system_error>

namespace TK4CPP::Encode::detail {

/** @brief Local alias for std::filesystem used throughout this file. */
namespace fs = std::filesystem;

namespace {

/** @brief Size of the read buffer used for streams: 64 KiB. */
constexpr std::size_t kChunkSize = 64 * 1024;

/**
 * @brief Builds an unexpected IoError.
 * @param detail   Free text stored in Error::detail.
 * @param position Value stored in Error::position (input bytes consumed).
 * @return The error, ready to be returned from a function yielding `std::expected`.
 */
[[nodiscard]] std::unexpected<Error> ioError(std::string detail, std::size_t position = 0) {
    return std::unexpected(Error{ErrorCode::IoError, position, std::move(detail)});
}

/**
 * @brief Formats a diagnostic of the form `"<what>: <path>"`, with the system error text when given.
 * @param what Short description of the failed step.
 * @param path Path involved.
 * @param ec   Optional system error; when set, its message is appended in parentheses.
 * @return The formatted text.
 */
[[nodiscard]] std::string describe(std::string_view what, const fs::path& path, const std::error_code& ec = {}) {
    std::string text{what};
    text += ": ";
    text += path.string();
    if (ec) {
        text += " (";
        text += ec.message();
        text += ')';
    }
    return text;
}

/**
 * @brief Writes and clears the buffer.
 * @param buffer Bytes to write; cleared when non-empty.
 * @param out    Destination stream.
 * @return `false` if the stream is in a failed state after the write.
 */
bool flushTo(std::string& buffer, std::ostream& out) {
    if (!buffer.empty()) {
        out.write(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        buffer.clear();
    }
    return static_cast<bool>(out);
}

/**
 * @brief Calls `consume(chunk, consumed)` for every chunk of the stream and reports read failures.
 *
 * @par Algorithm
 * -# Read up to kChunkSize bytes into a buffer.
 * -# If any bytes were read, call `consume` with a view of them and the count of bytes consumed before them.
 * -# Repeat until the stream is no longer good.
 * -# If the stream is bad or stopped without reaching EOF, return IoError "read failed"
 *    with the number of bytes consumed.
 * @tparam Consume Callable `(std::string_view, std::size_t) -> std::expected<void, Error>`.
 * @param in      Source stream.
 * @param consume Chunk handler; a failure stops the loop and is returned unchanged.
 * @return Success or the first error returned by `consume` or the read failure.
 */
template <class Consume>
std::expected<void, Error> readChunks(std::istream& in, Consume&& consume) {
    std::vector<char> buffer(kChunkSize);
    std::size_t consumed = 0;
    while (in) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto count = static_cast<std::size_t>(in.gcount());
        if (count != 0) {
            if (auto r = consume(std::string_view{buffer.data(), count}, consumed); !r) {
                return r;
            }
            consumed += count;
        }
    }
    if (in.bad() || !in.eof()) {
        return ioError("read failed", consumed);
    }
    return {};
}

/** @brief A stream transformation (encode or decode) between two streams. */
using RunFunction = std::function<std::expected<void, Error>(std::istream&, std::ostream&)>;

/**
 * @brief Runs a stream transformation from a file to a file, writing through a temporary file.
 *
 * @par Algorithm
 * -# Check that `input` is a regular file; check that `output` is not the same file and,
 *    when it exists, that overwriting is allowed.
 * -# Create the parent folder of `output` when requested.
 * -# Open the input in binary mode.
 * -# Write to `<output>.tk4tmp` (truncating any existing file) through `run`, then close it.
 * -# On success rename the temporary file over `output`; on any failure remove the temporary file.
 *
 * @param run     The transformation to run.
 * @param input   Input file.
 * @param output  Output file.
 * @param options Overwrite and directory-creation policy.
 * @return Success or an IoError (or the error returned by `run`).
 */
std::expected<void, Error> transformFile(const RunFunction& run, const fs::path& input, const fs::path& output,
                                         const FileOptions& options) {
    std::error_code ec;
    if (!fs::is_regular_file(input, ec)) {
        return ioError(describe("input is not a readable regular file", input, ec));
    }
    if (fs::exists(output, ec)) {
        std::error_code same;
        if (fs::equivalent(input, output, same)) {
            return ioError(describe("input and output are the same file", output));
        }
        if (!options.overwrite) {
            return ioError(describe("output already exists", output));
        }
    }
    if (options.createDirectories && output.has_parent_path()) {
        fs::create_directories(output.parent_path(), ec);
        if (ec) {
            return ioError(describe("cannot create output folder", output.parent_path(), ec));
        }
    }

    std::ifstream in(input, std::ios::binary);
    if (!in) {
        return ioError(describe("cannot open input", input));
    }

    fs::path temp = output;
    temp += ".tk4tmp";

    std::expected<void, Error> result;
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) {
            return ioError(describe("cannot create output", temp));
        }
        result = run(in, out);
        out.close();
        if (result && out.fail()) {
            result = ioError(describe("cannot write output", temp));
        }
    }

    if (result) {
        fs::rename(temp, output, ec);
        if (ec) {
            result = ioError(describe("cannot move output into place", output, ec));
        }
    }
    if (!result) {
        std::error_code ignored;
        fs::remove(temp, ignored);
    }
    return result;
}

/**
 * @brief Runs a stream transformation from a file into memory.
 *
 * @param run   The transformation to run.
 * @param input Input regular file.
 * @return The produced bytes as a string, or an IoError or the error returned by `run`.
 */
std::expected<std::string, Error> transformFileToString(const RunFunction& run, const fs::path& input) {
    std::error_code ec;
    if (!fs::is_regular_file(input, ec)) {
        return ioError(describe("input is not a readable regular file", input, ec));
    }
    std::ifstream in(input, std::ios::binary);
    if (!in) {
        return ioError(describe("cannot open input", input));
    }
    std::ostringstream out(std::ios::binary);
    if (auto r = run(in, out); !r) {
        return std::unexpected(std::move(r.error()));
    }
    return std::move(out).str();
}

/**
 * @brief Tells whether `child` is a path strictly inside `parent` (lexically, after canonicalisation by the caller).
 * @param child  Path to test.
 * @param parent Candidate ancestor.
 * @return `true` if the relative path from `parent` to `child` is non-empty, not `.`, and does not start with `..`.
 */
[[nodiscard]] bool isStrictlyInside(const fs::path& child, const fs::path& parent) {
    const fs::path relative = child.lexically_relative(parent);
    return !relative.empty() && relative != "." && *relative.begin() != "..";
}

/**
 * @brief Appends every regular file reached by a directory iterator to `files`.
 *
 * The iteration stops at the first error reported by the iterator.
 * @tparam Iterator fs::directory_iterator or fs::recursive_directory_iterator.
 * @param it    Iterator positioned at the first entry.
 * @param files Destination list.
 * @param ec    In: the error from opening the iterator. Out: the error that stopped the walk, if any.
 * @return `true` if the walk completed without error.
 */
template <class Iterator>
bool collectRegularFiles(Iterator it, std::vector<fs::path>& files, std::error_code& ec) {
    const Iterator end;
    for (; !ec && it != end; it.increment(ec)) {
        std::error_code entryEc;
        if (it->is_regular_file(entryEc)) {
            files.push_back(it->path());
        }
    }
    return !ec;
}

/** @brief A single-file transformation with the folder-level options applied. */
using FileFunction = std::function<std::expected<void, Error>(const fs::path&, const fs::path&, const FileOptions&)>;

/**
 * @brief Shared folder walker.
 *
 * @par Algorithm
 * -# Resolve the suffix: `options.suffix` if set, otherwise `defaultSuffix`.
 * -# Require `inputDir` to be a directory.
 * -# Collect the regular files (recursively when requested); any iteration error fails the call.
 * -# Sort the list.
 * -# If `outputDir` is strictly inside `inputDir` (canonical paths), skip sources already inside `outputDir`.
 * -# For each source compute the target: encoding appends the suffix to `outputDir / relative`;
 *    decoding requires the suffix (and a non-empty stem), strips it and places the result in
 *    `outputDir / relative.parent_path()`. Files that do not match are counted as skipped.
 * -# Run `processFile` on the pair, record the entry, count the outcome and stop after a failure if `stopOnError`.
 *
 * @param encoding      True for encoding (suffix appended), false for decoding (suffix required and stripped).
 * @param processFile   Single-file operation.
 * @param inputDir      Folder to read.
 * @param outputDir     Folder to write.
 * @param options       Folder options.
 * @param defaultSuffix Suffix used when none is set in `options`.
 * @return The report, or an IoError if the input folder cannot be read.
 */
std::expected<FolderReport, Error> transformFolder(bool encoding, const FileFunction& processFile,
                                                   const fs::path& inputDir, const fs::path& outputDir,
                                                   const FolderOptions& options, std::string_view defaultSuffix) {
    const std::string suffix = options.suffix.value_or(std::string{defaultSuffix});

    std::error_code ec;
    if (!fs::is_directory(inputDir, ec)) {
        return ioError(describe("input is not a folder", inputDir, ec));
    }

    std::vector<fs::path> files;
    const bool listed = options.recursive
                            ? collectRegularFiles(fs::recursive_directory_iterator(inputDir, ec), files, ec)
                            : collectRegularFiles(fs::directory_iterator(inputDir, ec), files, ec);
    if (!listed) {
        return ioError(describe("cannot list folder", inputDir, ec));
    }
    std::ranges::sort(files);

    // An output folder nested in the input folder must not be processed again.
    std::error_code canonEc;
    const fs::path inputCanonical  = fs::weakly_canonical(inputDir, canonEc);
    const fs::path outputCanonical = fs::weakly_canonical(outputDir, canonEc);
    const bool outputInsideInput = !canonEc && outputCanonical != inputCanonical &&
                                   isStrictlyInside(outputCanonical, inputCanonical);

    const FileOptions fileOptions{.overwrite = options.overwrite, .createDirectories = true};

    FolderReport report;
    for (const fs::path& source : files) {
        if (outputInsideInput) {
            std::error_code e;
            if (isStrictlyInside(fs::weakly_canonical(source, e), outputCanonical)) {
                ++report.skipped;
                continue;
            }
        }

        const fs::path relative = source.lexically_relative(inputDir);
        fs::path target;
        if (encoding) {
            target = outputDir / relative;
            target += suffix;
        } else {
            const std::string name = relative.filename().string();
            if (suffix.empty() || name.size() <= suffix.size() || !name.ends_with(suffix)) {
                ++report.skipped;
                continue;
            }
            target = outputDir / relative.parent_path() / name.substr(0, name.size() - suffix.size());
        }

        FolderEntry entry{source, target, processFile(source, target, fileOptions)};
        if (entry.result) {
            ++report.succeeded;
        } else {
            ++report.failed;
        }
        const bool stop = !entry.result && options.stopOnError;
        report.entries.push_back(std::move(entry));
        if (stop) {
            break;
        }
    }
    return report;
}

} // namespace

// ---------------------------------------------------------------------------
// Streams
// ---------------------------------------------------------------------------

/**
 * @brief Encodes everything readable from a stream.
 * @param factory Creates the encoder used for this run.
 * @param in      Source stream, read until EOF.
 * @param out     Destination stream; flushed before returning.
 * @return Success, or an IoError if reading or writing failed.
 *
 * @par Algorithm
 * -# Create one encoder from the factory and an output buffer.
 * -# For each input chunk: encode into the buffer, write it to `out` and clear it.
 * -# Call finish(), write the remaining characters and flush `out`.
 * @note Write failures return IoError "write failed"; the position is the consumed count for
 *       chunk writes and 0 for the final write.
 */
std::expected<void, Error> encodeStream(const EncodeFactory& factory, std::istream& in, std::ostream& out) {
    const EncodeStep step = factory();
    std::string encoded;

    auto read = readChunks(in, [&](std::string_view chunk, std::size_t consumed) -> std::expected<void, Error> {
        step.update(std::as_bytes(std::span{chunk.data(), chunk.size()}), encoded);
        if (!flushTo(encoded, out)) {
            return ioError("write failed", consumed + chunk.size());
        }
        return {};
    });
    if (!read) {
        return read;
    }

    step.finish(encoded);
    if (!flushTo(encoded, out) || !out.flush()) {
        return ioError("write failed");
    }
    return {};
}

/**
 * @brief Decodes everything readable from a text stream.
 * @param factory Creates the decoder used for this run.
 * @param in      Source stream with encoded text, read until EOF.
 * @param out     Destination stream receiving the decoded bytes.
 * @return Success, the decoding Error (offset from the start of `in`), or an IoError.
 *
 * @par Algorithm
 * -# Create one decoder from the factory and an output buffer.
 * -# For each input chunk: decode into the buffer. On a decoding error return it without writing
 *    the buffer, so the failing chunk's bytes are dropped. Otherwise write the buffer and clear it.
 * -# Call finish() (final validation) and, if it succeeds, write the remaining bytes and flush `out`.
 * @note Decoding error positions are relative to the start of `in`.
 */
std::expected<void, Error> decodeStream(const DecodeFactory& factory, std::istream& in, std::ostream& out) {
    const DecodeStep step = factory();
    std::string decoded;

    auto read = readChunks(in, [&](std::string_view chunk, std::size_t consumed) -> std::expected<void, Error> {
        if (auto r = step.update(chunk, decoded); !r) {
            return r;
        }
        if (!flushTo(decoded, out)) {
            return ioError("write failed", consumed + chunk.size());
        }
        return {};
    });
    if (!read) {
        return read;
    }

    if (auto r = step.finish(decoded); !r) {
        return r;
    }
    if (!flushTo(decoded, out) || !out.flush()) {
        return ioError("write failed");
    }
    return {};
}

// ---------------------------------------------------------------------------
// Files
// ---------------------------------------------------------------------------

/**
 * @brief Encodes a file through a temporary file.
 * @param factory Creates the encoder.
 * @param input   Input file.
 * @param output  Output file.
 * @param options Overwrite and directory-creation policy.
 * @return Success or an IoError; see transformFile().
 */
std::expected<void, Error> encodeFile(const EncodeFactory& factory, const fs::path& input, const fs::path& output,
                                      const FileOptions& options) {
    return transformFile([&](std::istream& in, std::ostream& out) { return encodeStream(factory, in, out); },
                         input, output, options);
}

/**
 * @brief Decodes a file through a temporary file.
 * @param factory Creates the decoder.
 * @param input   Input file.
 * @param output  Output file.
 * @param options Overwrite and directory-creation policy.
 * @return Success, a decoding Error or an IoError; see transformFile().
 */
std::expected<void, Error> decodeFile(const DecodeFactory& factory, const fs::path& input, const fs::path& output,
                                      const FileOptions& options) {
    return transformFile([&](std::istream& in, std::ostream& out) { return decodeStream(factory, in, out); },
                         input, output, options);
}

/**
 * @brief Encodes a file and returns the text.
 * @param factory Creates the encoder.
 * @param input   Input file.
 * @return The encoded text or an IoError; see transformFileToString().
 */
std::expected<std::string, Error> encodeFileToString(const EncodeFactory& factory, const fs::path& input) {
    return transformFileToString([&](std::istream& in, std::ostream& out) { return encodeStream(factory, in, out); },
                                 input);
}

/**
 * @brief Decodes a file and returns the bytes as a string.
 * @param factory Creates the decoder.
 * @param input   Input file.
 * @return The decoded bytes or an error; see transformFileToString().
 */
std::expected<std::string, Error> decodeFileToString(const DecodeFactory& factory, const fs::path& input) {
    return transformFileToString([&](std::istream& in, std::ostream& out) { return decodeStream(factory, in, out); },
                                 input);
}

// ---------------------------------------------------------------------------
// Folders
// ---------------------------------------------------------------------------

/**
 * @brief Encodes a folder tree.
 * @param factory       Creates the encoder.
 * @param inputDir      Folder to read.
 * @param outputDir     Folder to write.
 * @param options       Folder options.
 * @param defaultSuffix Suffix used when none is set.
 * @return The report or an IoError; see transformFolder() with `encoding == true`.
 */
std::expected<FolderReport, Error> encodeFolder(const EncodeFactory& factory, const fs::path& inputDir,
                                                const fs::path& outputDir, const FolderOptions& options,
                                                std::string_view defaultSuffix) {
    return transformFolder(
        true,
        [&](const fs::path& in, const fs::path& out, const FileOptions& fileOptions) {
            return encodeFile(factory, in, out, fileOptions);
        },
        inputDir, outputDir, options, defaultSuffix);
}

/**
 * @brief Decodes a folder tree.
 * @param factory       Creates the decoder.
 * @param inputDir      Folder to read.
 * @param outputDir     Folder to write.
 * @param options       Folder options.
 * @param defaultSuffix Suffix used when none is set.
 * @return The report or an IoError; see transformFolder() with `encoding == false`.
 */
std::expected<FolderReport, Error> decodeFolder(const DecodeFactory& factory, const fs::path& inputDir,
                                                const fs::path& outputDir, const FolderOptions& options,
                                                std::string_view defaultSuffix) {
    return transformFolder(
        false,
        [&](const fs::path& in, const fs::path& out, const FileOptions& fileOptions) {
            return decodeFile(factory, in, out, fileOptions);
        },
        inputDir, outputDir, options, defaultSuffix);
}

} // namespace TK4CPP::Encode::detail
