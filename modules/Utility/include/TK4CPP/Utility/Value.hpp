#pragma once

/**
 * @file Value.hpp
 * @brief Generic class for runtime-typed values: integers, doubles, strings and file artifacts.
 * @details Everything in this header lives in namespace TK4CPP::Utility. The only piece in namespace std is the
 *          specialisation of std::hash for Value.
 *
 *          Layout:
 *            - FileArtifact: file handling (disk to memory, copy, save). A file can be on disk, in memory, or both.
 *            - VariableValue: the alias std::variant<int, double, std::string, FileArtifact>.
 *            - Value: a rich wrapper around the variant, with typed access, conversions and comparisons.
 *            - ValueFactory: factory functions with three ownership policies (shared_ptr, unique_ptr, by value) and clones.
 *
 *          Exceptions used by this header: TypeError, ConversionError and FileError, all derived from std::runtime_error.
 * @since 0.1.0
 */

#include <variant>
#include "TK4CPP/Utility/Export.h"
#include <string>
#include <string_view>
#include <vector>
#include <memory>
#include <stdexcept>
#include <optional>
#include <type_traits>
#include <concepts>
#include <compare>
#include <format>
#include <ostream>
#include <fstream>
#include <filesystem>
#include <span>
#include <cstddef>
#include <cstring>


namespace TK4CPP {
	namespace Utility {

		// ================================================================
		//  Internal helpers (detail)
		// ================================================================

		/**
		 * @brief Implementation details of Value and FileArtifact. Not part of the public interface.
		 */
		namespace detail {

			/**
			 * @brief Visitor built from several lambdas, used with std::visit.
			 * @details Inherits the call operators of all the lambdas, so std::visit can pick one overload per alternative.
			 * @tparam Fs Lambda types.
			 * @see https://en.cppreference.com/w/cpp/utility/variant/visit
			 */
			template<typename... Fs>
			struct overloaded : Fs... { using Fs::operator()...; };

			/**
			 * @brief Compile-time test whether a type is one of the alternatives of a std::variant.
			 * @details The primary template is false; the specialisation compares the decayed type with each alternative.
			 * @tparam T       Candidate type (cv and reference qualifiers are ignored).
			 * @tparam Variant std::variant type to test against.
			 */
			/// Compile-time membership test for a std::variant
			template<typename T, typename Variant>
			struct is_in_variant : std::false_type {};

			/// Specialisation: true if the decayed T is the same as one of the alternatives.
			template<typename T, typename... Types>
			struct is_in_variant<T, std::variant<Types...>>
				: std::bool_constant<(std::same_as<std::remove_cvref_t<T>, Types> || ...)>
			{
			};

			/**
			 * @brief Value of is_in_variant<T, Variant>.
			 * @tparam T       Candidate type.
			 * @tparam Variant std::variant type.
			 */
			template<typename T, typename Variant>
			inline constexpr bool is_in_variant_v = is_in_variant<T, Variant>::value;

		} // namespace detail


		// ================================================================
		//  Domain exceptions
		// ================================================================

		/**
		 * @brief Thrown when a Value is accessed as a type it does not hold (see Value::as()).
		 */
		struct TK4CPP_UTILITY_EXPORT TypeError : std::runtime_error {
			using std::runtime_error::runtime_error;
		};

		/**
		 * @brief Thrown when a value cannot be converted to the requested numeric type (see Value::to_double(), Value::to_int()).
		 */
		struct TK4CPP_UTILITY_EXPORT ConversionError : std::runtime_error {
			using std::runtime_error::runtime_error;
		};

		/**
		 * @brief Thrown by FileArtifact when a file cannot be loaded, saved or copied, or when no data is available.
		 */
		struct TK4CPP_UTILITY_EXPORT FileError : std::runtime_error {
			using std::runtime_error::runtime_error;
		};


		// ================================================================
		//  FileArtifact
		//
		//  Represents a file that can be:
		//    - on disk only     (source_path set, empty buffer)
		//    - in memory only   (buffer populated, empty source_path)
		//    - both             (buffer populated + source_path as origin)
		//
		//  Main operations:
		//    load()          - read source_path into the internal buffer
		//    save(dest)      - write the buffer to dest (or to source_path if dest is omitted)
		//    copy_to(dest)   - copy the file from source_path to dest (without passing through RAM)
		//    save_or_copy(d) - use copy_to if the buffer is empty, otherwise save
		// ================================================================

		class FileArtifact;
		/// Stream insertion for FileArtifact (declared before the class so the export attribute applies).
		TK4CPP_UTILITY_EXPORT std::ostream& operator<<(std::ostream& os, const FileArtifact& fa);

		/**
		 * @brief A file that lives on disk, in memory, or both.
		 * @details The class keeps two independent facets: an optional path (source_path()) and an optional byte
		 *          buffer held through a std::shared_ptr. Mode reports which facets are present. The state diagram below
		 *          shows the transitions made by the member functions.
		 *
		 *          Buffers are never modified in place. Every operation that changes the content (load(true), set_text(),
		 *          set_bytes(), unload()) replaces the pointer. Copies of a FileArtifact therefore share the bytes until one of
		 *          them changes its content, and they are independent afterwards.
		 *
		 *          Identity (operator==, operator<=>) is based only on (source_path, mime_type). The buffer is not part of it.
		 *
		 * @par State diagram
		 * @dot
		 * digraph fileArtifactStates {
		 *     rankdir=LR;
		 *     node [shape=box, style=rounded, fontname="Helvetica", fontsize=10];
		 *     edge [fontname="Helvetica", fontsize=9];
		 *     start    [label="constructed", shape=circle, width=0.3, label=""];
		 *     disk     [label="DiskOnly\n(source, no buffer)\nmode() = disk_only"];
		 *     mem      [label="MemoryOnly\n(buffer, no source)\nmode() = memory_only"];
		 *     both     [label="DiskAndMem\n(source and buffer)\nmode() = disk_and_mem"];
		 *     start -> disk [label="FileArtifact(path)"];
		 *     start -> mem  [label="FileArtifact(text / bytes)"];
		 *     start -> both [label="FileArtifact(path, bytes)"];
		 *     disk -> both  [label="load()\nset_text() / set_bytes()"];
		 *     both -> disk  [label="unload()"];
		 *     both -> both  [label="load(true)\nset_text() / set_bytes()"];
		 *     mem  -> mem   [label="set_text() / set_bytes()"];
		 *     mem  -> disk  [label="unload() (no source: the\nobject becomes empty)"];
		 * }
		 * @enddot
		 *
		 * @par Thread safety
		 * Const members may run concurrently. Non-const members (load(), unload(), set_text(), set_bytes(), load_text())
		 * change the object and need external synchronisation.
		 * @since 0.1.0
		 */
		class TK4CPP_UTILITY_EXPORT FileArtifact {
		public:
			/// Byte buffer type used by FileArtifact.
			using Buffer = std::vector<std::byte>;

			// ---- Construction mode ------------------------------------

			/**
			 * @brief Which facets of a FileArtifact are present, as reported by mode().
			 * @details Note that mode() reports disk_only for a default-constructed object, which has neither a path nor
			 *          data. See the notes on mode().
			 */
			enum class Mode {
				disk_only,    ///< solo path, niente buffer
				memory_only,  ///< solo buffer, niente path sorgente
				disk_and_mem, ///< path sorgente + buffer (già caricato o da caricare)
			};

			// ---- Constructors ------------------------------------------------

			/**
			 * @brief Default constructor: no path, no data, MIME type application/octet-stream.
			 * @details Such an object reports mode() == disk_only, has_source() false and has_buffer() false.
			 */
			FileArtifact() = default;

			// ------------------------------------------------------------------
			// "Path on disk" constructors - require an explicit std::filesystem::path
			// to avoid ambiguity with the text constructors.
			// ------------------------------------------------------------------

			/**
			 * @brief Path on disk only (lazy: the file is not read yet).
			 * @param src  Path of the file.
			 * @param mime MIME type stored with the object (default application/octet-stream).
			 */
			/// Only a path on disk (lazy: the file is not read immediately)
			explicit FileArtifact(std::filesystem::path src,
				std::string           mime = "application/octet-stream");

			// ------------------------------------------------------------------
			// "Buffer in memory" constructors - accept text or raw bytes.
			// const char* is handled by a dedicated overload that wins over the
			// implicit conversions to path or string_view.
			// ------------------------------------------------------------------

			/**
			 * @brief Memory buffer from a C string (copies the characters, without the terminating NUL).
			 * @param text Text, must not be null.
			 * @param mime MIME type (default text/plain).
			 */
			/// Buffer from const char* - resolves the path vs string_view ambiguity
			FileArtifact(const char* text, std::string mime = "text/plain");

			/**
			 * @brief Memory buffer from a std::string (copies the characters).
			 * @param text Text.
			 * @param mime MIME type (default text/plain).
			 */
			/// Buffer from std::string
			FileArtifact(std::string text, std::string mime = "text/plain");

			/**
			 * @brief Memory buffer from a string view (copies the characters); the base of the other text constructors.
			 * @param text Text.
			 * @param mime MIME type (default text/plain).
			 */
			/// Buffer from a text string (string_view - base constructor)
			FileArtifact(std::string_view text, std::string mime = "text/plain");

			/**
			 * @brief Memory buffer taking ownership of a byte vector (moved, not copied).
			 * @param data Bytes.
			 * @param mime MIME type (default application/octet-stream).
			 */
			/// Buffer from a raw vector<byte>
			FileArtifact(Buffer data, std::string mime = "application/octet-stream");

			/**
			 * @brief Memory buffer that copies a span of bytes.
			 * @param data Bytes to copy.
			 * @param mime MIME type (default application/octet-stream).
			 */
			/// Buffer from span<const byte> (copies the data)
			FileArtifact(std::span<const std::byte> data,
				std::string               mime = "application/octet-stream");

			/**
			 * @brief Path plus a buffer that is already available (both facets present, mode disk_and_mem).
			 * @param src  Path of the file the bytes come from. It is not read or checked.
			 * @param data Bytes (moved).
			 * @param mime MIME type.
			 */
			/// Source path + buffer already available
			FileArtifact(std::filesystem::path src, Buffer data,
				std::string mime = "application/octet-stream");

			// ---- Copy / Move ------------------------------------------------
			//
			// The buffer is shared (implicit copy-on-write semantics through shared_ptr).
			// A copy of FileArtifact shares the bytes until the first write.

			/// Copy: shares the buffer (no byte copy).
			FileArtifact(const FileArtifact&) = default;
			/// Move: transfers the path and the buffer pointer.
			FileArtifact(FileArtifact&&) = default;
			/// Copy assignment: shares the buffer.
			FileArtifact& operator=(const FileArtifact&) = default;
			/// Move assignment.
			FileArtifact& operator=(FileArtifact&&) = default;
			/// Destructor; the buffer is freed when the last sharing object goes away.
			~FileArtifact() = default;

			// ---- Query -------------------------------------------------------

			/**
			 * @brief True if a source path is set.
			 * @return True if the path is not empty (the file itself is not checked).
			 */
			[[nodiscard]] bool has_source()  const noexcept;

			/**
			 * @brief True if the buffer exists and is not empty.
			 * @details A zero-length buffer counts as no buffer, so an empty text artifact reports has_buffer() false.
			 * @return True if there is at least one byte in memory.
			 */
			[[nodiscard]] bool has_buffer()  const noexcept;

			/**
			 * @brief True if the MIME type starts with "text/".
			 * @return True for text types.
			 */
			[[nodiscard]] bool is_text()     const noexcept;

			/**
			 * @brief Which facets are present.
			 * @details disk_and_mem if there is both a source and a buffer; memory_only if only a buffer; otherwise disk_only.
			 *          Note that an object with neither facet (default constructed) reports disk_only.
			 * @return The mode.
			 */
			[[nodiscard]] Mode mode() const noexcept;

			/**
			 * @brief The source path (empty if none).
			 * @return A reference to the stored path.
			 */
			[[nodiscard]] const std::filesystem::path& source_path() const noexcept;

			/**
			 * @brief The MIME type.
			 * @return A reference to the stored MIME type string.
			 */
			[[nodiscard]] const std::string& mime_type()   const noexcept;

			/**
			 * @brief Size in bytes: the buffer size if a buffer exists, otherwise the size of the file on disk.
			 * @details When there is no buffer and no source the result is 0. When there is a source but no buffer, the
			 *          size comes from std::filesystem::file_size() without an error code.
			 * @return The size in bytes.
			 * @throws std::filesystem::filesystem_error if the file on disk cannot be measured.
			 */
			/// Size in bytes: if there is a buffer use it, otherwise read from disk
			[[nodiscard]] std::size_t size_bytes() const;

			// ---- Buffer access ------------------------------------------

			/**
			 * @brief Reference to the buffer.
			 * @return The buffer.
			 * @throws FileError if there is no buffer in memory (call load() first).
			 */
			/// Returns a reference to the buffer (throws FileError if not present)
			[[nodiscard]] const Buffer& buffer() const;

			/**
			 * @brief Read-only span over the buffer.
			 * @return A span of the bytes.
			 * @throws FileError if there is no buffer in memory.
			 */
			/// span<const byte> view of the buffer
			[[nodiscard]] std::span<const std::byte> bytes() const;

			/**
			 * @brief The buffer interpreted as text (no validation; UTF-8 is assumed).
			 * @return A copy of the bytes as a std::string.
			 * @throws FileError if there is no buffer in memory.
			 */
			/// Interprets the buffer as text (UTF-8 assumed)
			[[nodiscard]] std::string text() const;

			// ---- I/O operations ---------------------------------------------

			/**
			 * @brief Load source_path into the internal buffer.
			 * @details Does nothing if a buffer already exists, unless force is set. When loading, the file is opened in binary
			 *          mode, its size is taken from the end position, and the bytes are read in one call. The new buffer replaces the
			 *          old pointer.
			 * @param force If true, reload even if the buffer is already present.
			 * @throws FileError if source_path is empty, the file cannot be opened, or the read is short.
			 * @warning The size comes from tellg(). A non-seekable source returns a bogus size, and the allocation then fails.
			 */
			/// Loads source_path into the internal buffer.
			/// @param force  If true, reload even if the buffer is already present.
			/// @throws FileError if source_path is empty or the file cannot be read.
			void load(bool force = false);

			/**
			 * @brief Release the buffer from memory (keeps the source_path).
			 * @details After this call mode() is disk_only if a source is set; if there was no source the object becomes empty.
			 */
			/// Release the buffer from memory (keeps the source_path).
			void unload() noexcept;

			/**
			 * @brief Save the buffer to dest (or to source_path if dest is omitted).
			 * @details Creates the parent directories of the destination, then writes the whole buffer with one write().
			 *          The file is truncated first. The stream is closed at the end of the function; a close error is not checked.
			 * @param dest Destination; if it is not set, source_path is used.
			 * @throws FileError if there is no buffer, no destination, the file cannot be opened, or the write fails.
			 * @throws std::filesystem::filesystem_error if the parent directory cannot be created (not converted to FileError).
			 */
			/// Saves the buffer to dest (or to source_path if dest is omitted).
			/// @throws FileError if there is no buffer or no destination.
			void save(std::optional<std::filesystem::path> dest = std::nullopt) const;

			/**
			 * @brief Copy the file from source_path to dest without passing through RAM.
			 *        Uses std::filesystem::copy_file (efficient, no user buffering).
			 * @details The on-disk original is copied, even if the buffer has been changed in memory. Use save_or_copy() to
			 *          honour an in-memory change.
			 * @param dest    Destination path. Its parent directories are created first.
			 * @param options Overwrite policy (default: overwrite_existing).
			 * @throws FileError if source_path is empty or the copy fails (the std error message is included).
			 * @throws std::filesystem::filesystem_error if the parent directory cannot be created.
			 */
			/// Copies the file from source_path to dest without passing through RAM.
			/// @param options  Overwrite options (default: overwrite_existing).
			/// @throws FileError if source_path is empty or the copy fails.
			void copy_to(const std::filesystem::path& dest,
				std::filesystem::copy_options options =
				std::filesystem::copy_options::overwrite_existing) const;

			/**
			 * @brief Unified operation: uses copy_to() if the buffer is empty, otherwise save().
			 *        Covers all cases:
			 *          memory -> dest      (save)
			 *          disk   -> dest      (copy_to, zero-copy)
			 *          disk+mem -> dest    (save, uses the buffer)
			 * @details The decision is made on has_buffer(). A buffer that is present is always written, so an in-memory change
			 *          is never lost.
			 * @param dest Destination.
			 * @throws FileError as save() or copy_to() does.
			 */
			/// Unified operation: uses copy_to() if the buffer is empty, otherwise save().
			void save_or_copy(const std::filesystem::path& dest) const;

			/**
			 * @brief Load source_path and return the text as a std::string.
			 *        Convenient for text files without calling load() explicitly.
			 * @return The file content as text.
			 * @throws FileError as load() does.
			 */
			/// Loads source_path and returns its text as std::string.
			[[nodiscard]] std::string load_text();

			/**
			 * @brief Replace the buffer with a new string of text (copies the characters).
			 * @param t Text.
			 */
			/// Replaces the buffer with a new text string.
			void set_text(std::string_view t);

			/**
			 * @brief Replace the buffer with new bytes (copies them).
			 * @param data Bytes.
			 */
			/// Replaces the buffer with new binary bytes.
			void set_bytes(std::span<const std::byte> data);

			// ---- Comparison --------------------------------------------------
			//
			// Identity is based on (source_path, mime_type).
			// Two FileArtifacts with the same path but different buffers are "equal"
			// as resource identity - a deliberate choice for use in variant/map.

			/**
			 * @brief Identity comparison on (source_path, mime_type).
			 * @details The buffer and its size are not compared. Two objects with the same path and MIME type are equal even if their
			 *          buffers differ.
			 * @param rhs Object to compare with.
			 * @return True if the path strings and the MIME types are equal.
			 */
			[[nodiscard]] bool operator==(const FileArtifact& rhs) const noexcept;

			/**
			 * @brief Three-way comparison on (source_path string, mime_type).
			 * @param rhs Object to compare with.
			 * @return The strong ordering: the path strings are compared first, then the MIME types.
			 */
			[[nodiscard]] std::strong_ordering operator<=>(const FileArtifact& rhs) const noexcept;

			// ---- Description ------------------------------------------------

			/**
			 * @brief Diagnostic text such as "FileArtifact{path='...', mime='...', size=..., buffered=...}".
			 * @details The size is the buffer size if there is one, otherwise the on-disk size if the file exists.
			 * @return The text.
			 * @throws std::filesystem::filesystem_error if the file's existence or size cannot be determined.
			 */
			[[nodiscard]] std::string to_string() const;

		private:
			std::filesystem::path         source_path_;
			std::string                   mime_type_{ "application/octet-stream" };
			std::shared_ptr<Buffer>       buffer_;       ///< nullptr = nessun dato in RAM
		};


		// ================================================================
		//  Concepts
		// ================================================================

		/**
		 * @brief The variant that Value stores: an int, a double, a std::string or a FileArtifact.
		 */
		// Forward-declare VariableValue before the concepts that use it
		using VariableValue = std::variant<int, double, std::string, FileArtifact>;

		/**
		 * @brief Satisfied by any type that is, after removing cv and reference qualifiers, one of the alternatives of VariableValue.
		 * @tparam T Candidate type.
		 */
		template<typename T>
		concept VariantMember = detail::is_in_variant_v<std::remove_cvref_t<T>, VariableValue>;

		/**
		 * @brief Satisfied by an integral or floating-point type.
		 * @tparam T Candidate type.
		 */
		template<typename T>
		concept Numeric = std::integral<T> || std::floating_point<T>;


		// ================================================================
		//  Value - rich wrapper around VariableValue
		// ================================================================

		class Value;
		/// Stream insertion for Value (declared before the class so the export attribute applies).
		TK4CPP_UTILITY_EXPORT std::ostream& operator<<(std::ostream& os, const Value& v);

		/**
		 * @brief A runtime-typed value holding one of int, double, std::string or FileArtifact.
		 * @details Value has no default state: Value() = delete. Use std::optional<Value> to represent "no value".
		 *          Construction from a compatible type is implicit where it is unambiguous. Numeric types that are not
		 *          exactly one of the alternatives are narrowed to int or double (see the constructor that takes a
		 *          Numeric parameter).
		 *
		 *          Comparison: operator== requires the same alternative and equal contents. operator<=> returns
		 *          std::partial_ordering: different alternatives are unordered, and NaN is unordered with everything.
		 *
		 * @par Example
		 *      @code
		 *      Value v = 42;                 // int
		 *      Value s = "text";             // std::string
		 *      if (auto n = v.get<int>()) { ... }
		 *      std::string shown = v.to_string();
		 *      @endcode
		 * @since 0.1.0
		 */
		class TK4CPP_UTILITY_EXPORT Value {
		public:
			/// The variant type that holds the value.
			using variant_type = VariableValue;

			// ---- Constructors ------------------------------------------------

			/// No default value: use std::optional<Value> for an empty slot.
			Value() = delete;   // usa std::optional<Value> per il caso "vuoto"

			/**
			 * @brief Construct from any variant alternative (perfect forwarding).
			 * @tparam T A type satisfying VariantMember.
			 * @param v The value; it is forwarded into the variant.
			 */
			/// Constructor from any variant member (perfect-forward)
			template<VariantMember T>
			explicit(false) Value(T&& v)    // NOLINT(google-explicit-constructor)
				: data_(std::forward<T>(v)) {
			}

			/**
			 * @brief Construct from a variant value.
			 * @param v The variant (moved).
			 */
			/// Constructor from the raw variant
			explicit Value(VariableValue v) noexcept;

			/**
			 * @brief Construct a string value from a C string literal.
			 * @param s Null-terminated text; must not be null.
			 */
			/// From a C-string literal -> std::string
			explicit(false) Value(const char* s);

			/**
			 * @brief Construct from a numeric type that is not one of the variant alternatives (for example long or float).
			 * @details Integral types become int (static_cast, so values out of the int range wrap silently). Floating types
			 *          become double.
			 * @tparam N Numeric type that is not a VariantMember.
			 * @param n  Value to store.
			 * @warning An integral value outside [INT_MIN, INT_MAX] is truncated without any error.
			 */
			/// From a Numeric that is not an exact match in the variant (long->int, float->double)
			template<Numeric N>
				requires (!VariantMember<N>)
			explicit Value(N n) {
				if constexpr (std::integral<N>)
					data_ = static_cast<int>(n);
				else
					data_ = static_cast<double>(n);
			}

			// ---- Copy / Move ------------------------------------------------

			/// Copy (the FileArtifact buffers are shared, the strings are copied).
			Value(const Value&) = default;
			/// Move.
			Value(Value&&) = default;
			/// Copy assignment.
			Value& operator=(const Value&) = default;
			/// Move assignment.
			Value& operator=(Value&&) = default;
			/// Destructor.
			~Value() = default;

			// ---- Assignment -------------------------------------------------

			/**
			 * @brief Assign any variant alternative.
			 * @tparam T A VariantMember type.
			 * @param v The new value.
			 * @return *this.
			 */
			template<VariantMember T>
			Value& operator=(T&& v) { data_ = std::forward<T>(v); return *this; }

			/**
			 * @brief Assign a C string as std::string.
			 * @param s Null-terminated text; must not be null.
			 * @return *this.
			 */
			Value& operator=(const char* s);

			// ---- Typed access ------------------------------------------

			/**
			 * @brief Reference to the held alternative T.
			 * @tparam T Requested alternative (VariantMember).
			 * @return A reference to the stored value.
			 * @throws TypeError if the held alternative is not T. The message names both types.
			 */
			template<VariantMember T>
			[[nodiscard]] T& as() {
				if (auto* p = std::get_if<T>(&data_)) return *p;
				throw TypeError(std::format("Value::as<{}>() — tipo interno è '{}'",
					type_name_static<T>(), type_name()));
			}

			/**
			 * @brief Const reference to the held alternative T.
			 * @tparam T Requested alternative.
			 * @return A const reference to the stored value.
			 * @throws TypeError if the held alternative is not T.
			 */
			template<VariantMember T>
			[[nodiscard]] const T& as() const {
				if (auto* p = std::get_if<T>(&data_)) return *p;
				throw TypeError(std::format("Value::as<{}>() const — tipo interno è '{}'",
					type_name_static<T>(), type_name()));
			}

			/**
			 * @brief A copy of the held alternative T, if it is T.
			 * @tparam T Requested alternative.
			 * @return The value, or std::nullopt if the held alternative is different. Never throws.
			 */
			template<VariantMember T>
			[[nodiscard]] std::optional<T> get() const noexcept {
				if (auto* p = std::get_if<T>(&data_)) return *p;
				return std::nullopt;
			}

			/**
			 * @brief Pointer to the held alternative T, or nullptr.
			 * @tparam T Requested alternative.
			 * @return A pointer into the value, or nullptr.
			 */
			template<VariantMember T>
			[[nodiscard]] T* get_if()       noexcept { return std::get_if<T>(&data_); }

			/**
			 * @brief Const pointer to the held alternative T, or nullptr.
			 * @tparam T Requested alternative.
			 * @return A const pointer into the value, or nullptr.
			 */
			template<VariantMember T>
			[[nodiscard]] const T* get_if() const noexcept { return std::get_if<T>(&data_); }

			// ---- Type queries ----------------------------------------------

			/**
			 * @brief True if the held alternative is T.
			 * @tparam T Alternative to test.
			 * @return The result of holds_alternative.
			 */
			template<VariantMember T>
			[[nodiscard]] bool holds() const noexcept {
				return std::holds_alternative<T>(data_);
			}

			/**
			 * @brief Zero-based index of the held alternative in VariableValue (int 0, double 1, string 2, FileArtifact 3).
			 * @return The variant index.
			 */
			[[nodiscard]] std::size_t type_index() const noexcept;

			/**
			 * @brief Name of the held alternative: "int", "double", "string" or "FileArtifact".
			 * @return The name.
			 */
			[[nodiscard]] std::string type_name() const noexcept;

			// ---- Visitor ----------------------------------------------------

			/**
			 * @brief Apply a visitor to the held alternative (std::visit).
			 * @tparam Visitor Callable accepting each alternative.
			 * @param vis The visitor.
			 * @return Whatever the visitor returns (decltype(auto)).
			 */
			template<typename Visitor>
			decltype(auto) visit(Visitor&& vis) { return std::visit(std::forward<Visitor>(vis), data_); }

			/**
			 * @brief Const version of visit().
			 * @tparam Visitor Callable accepting each alternative as const.
			 * @param vis The visitor.
			 * @return Whatever the visitor returns.
			 */
			template<typename Visitor>
			decltype(auto) visit(Visitor&& vis) const { return std::visit(std::forward<Visitor>(vis), data_); }

			/**
			 * @brief Build a new Value from the result of a visitor.
			 * @details The visitor's result must be a VariantMember or a Numeric type, otherwise the constructor does not compile.
			 * @tparam Visitor Callable accepting each alternative as const.
			 * @param vis The visitor.
			 * @return The new value.
			 */
			template<typename Visitor>
			[[nodiscard]] Value transform(Visitor&& vis) const {
				return Value{ std::visit(std::forward<Visitor>(vis), data_) };
			}

			// ---- Conversions ------------------------------------------------

			/**
			 * @brief Text form of the value.
			 * @details int: decimal digits. double: std::format("{}"), the shortest text that reads back as the same double
			 *          (7.0 gives "7", 0.1 gives "0.1", 1e20 gives "1e+20"). string: the string itself. FileArtifact: to_string().
			 * @return The text.
			 */
			[[nodiscard]] std::string to_string() const;

			/**
			 * @brief The value as a double.
			 * @return The number; an int is widened exactly as static_cast does.
			 * @throws ConversionError if the held alternative is a string or a FileArtifact. Strings are not parsed.
			 */
			[[nodiscard]] double to_double() const;

			/**
			 * @brief The value as an int.
			 * @return For an int, the value itself; for a double, the result of static_cast<int> (truncation towards zero).
			 * @throws ConversionError if the held alternative is a string or a FileArtifact.
			 * @warning For a double outside the int range, or NaN, the static_cast is undefined behaviour.
			 */
			[[nodiscard]] int to_int() const;

			/**
			 * @brief True if the value is "falsy".
			 * @details int 0, double 0.0 (NaN is not falsy), an empty string. A FileArtifact is never falsy.
			 * @return True for a falsy value.
			 */
			[[nodiscard]] bool is_falsy() const noexcept;

			/**
			 * @brief True if the value is not falsy (the negation of is_falsy()).
			 * @return True for a truthy value.
			 */
			[[nodiscard]] bool is_truthy()  const noexcept ;

			/**
			 * @brief True if the value holds an int or a double.
			 * @return True for a numeric alternative.
			 */
			[[nodiscard]] bool is_numeric() const noexcept ;

			// ---- Comparison --------------------------------------------------

			/**
			 * @brief Equality: the same alternative with equal contents.
			 * @details Uses std::variant equality. A FileArtifact compares by its identity (path and MIME type), not its bytes.
			 * @param rhs Value to compare with.
			 * @return True if equal.
			 */
			[[nodiscard]] bool operator==(const Value& rhs) const noexcept;

			/**
			 * @brief Partial ordering of values.
			 * @details Different alternatives are unordered. Same alternatives compare by content: numerically for int and
			 *          double (NaN is unordered), lexicographically for strings, and by FileArtifact identity otherwise.
			 * @param rhs Value to compare with.
			 * @return The partial ordering.
			 */
			[[nodiscard]] std::partial_ordering operator<=>(const Value& rhs) const noexcept;

			// ---- Raw access ------------------------------------------------

			/**
			 * @brief The underlying variant (const).
			 * @return A const reference to the variant.
			 */
			[[nodiscard]] const VariableValue& raw()       const noexcept;

			/**
			 * @brief The underlying variant (mutable).
			 * @details Changing the alternative through this reference bypasses the checks of the other members.
			 * @return A reference to the variant.
			 */
			[[nodiscard]] VariableValue& raw()             noexcept;

		private:
			/// The stored variant.
			VariableValue data_;

			/**
			 * @brief Compile-time name of T: "int", "double", "string", "FileArtifact", or "unknown".
			 * @tparam T Type to name.
			 * @return The name as a string_view.
			 */
			template<typename T>
			static constexpr std::string_view type_name_static() noexcept {
				if constexpr (std::same_as<T, int>)           return "int";
				else if constexpr (std::same_as<T, double>)   return "double";
				else if constexpr (std::same_as<T, std::string>)    return "string";
				else if constexpr (std::same_as<T, FileArtifact>)   return "FileArtifact";
				else return "unknown";
			}
		};


		// ================================================================
		//  ValueFactory
		// ================================================================

		/**
		 * @brief Factory functions for Value with three ownership policies, plus clones.
		 * @details Each function is static and stateless. Overloads taking const char* create a std::string alternative.
		 *          The template overloads accept any VariantMember.
		 */
		struct ValueFactory {
			/**
			 * @brief Create a shared Value from a variant member.
			 * @tparam T VariantMember type.
			 * @param v Value (forwarded).
			 * @return A std::shared_ptr<Value>.
			 */
			// shared_ptr
			template<VariantMember T>
			[[nodiscard]] static std::shared_ptr<Value> make_shared(T&& v) {
				return std::make_shared<Value>(std::forward<T>(v));
			}

			/**
			 * @brief Create a shared Value holding a std::string copied from a C string.
			 * @param s Text; must not be null.
			 * @return A std::shared_ptr<Value>.
			 */
			[[nodiscard]] static std::shared_ptr<Value> make_shared(const char* s);

			/**
			 * @brief Create a shared Value from a variant.
			 * @param v The variant (moved).
			 * @return A std::shared_ptr<Value>.
			 */
			[[nodiscard]] static std::shared_ptr<Value> make_shared(VariableValue v);

			/**
			 * @brief Create a unique Value from a variant member.
			 * @tparam T VariantMember type.
			 * @param v Value (forwarded).
			 * @return A std::unique_ptr<Value>.
			 */
			// unique_ptr
			template<VariantMember T>
			[[nodiscard]] static std::unique_ptr<Value> make_unique(T&& v) {
				return std::make_unique<Value>(std::forward<T>(v));
			}

			/**
			 * @brief Create a unique Value holding a std::string copied from a C string.
			 * @param s Text; must not be null.
			 * @return A std::unique_ptr<Value>.
			 */
			[[nodiscard]] static std::unique_ptr<Value> make_unique(const char* s);

			/**
			 * @brief Create a Value by value from a variant member.
			 * @tparam T VariantMember type.
			 * @param v Value (forwarded).
			 * @return The value.
			 */
			// by value
			template<VariantMember T>
			[[nodiscard]] static Value make(T&& v) { return Value{ std::forward<T>(v) }; }

			/**
			 * @brief Create a Value by value holding a std::string copied from a C string.
			 * @param s Text; must not be null.
			 * @return The value.
			 */
			[[nodiscard]] static Value make(const char* s);

			/**
			 * @brief Copy of a Value.
			 * @details Equivalent to copy construction. FileArtifact buffers are shared, not duplicated.
			 * @param src Source value.
			 * @return The copy.
			 */
			// clone
			[[nodiscard]] static Value clone(const Value& src);

			/**
			 * @brief Copy of a shared Value, allocated as a new object.
			 * @param src Source pointer; may be null.
			 * @return A new shared Value with the same content, or nullptr if @p src is null.
			 */
			[[nodiscard]] static std::shared_ptr<Value> clone_shared(const std::shared_ptr<Value>& src);
		};

	} // namespace TK4CPP::Utility
}

// ================================================================
//  std::hash specialization (the only piece outside TK4CPP::Utility)
// ================================================================

/**
 * @brief std::hash specialisation for TK4CPP::Utility::Value.
 * @details Hashes the held alternative with the standard hash of its type. For a FileArtifact the hash combines the hash of
 *          the path string with the hash of the MIME type, which is consistent with FileArtifact identity (the buffer
 *          is not hashed, as it is not compared).
 */
template<>
struct std::hash<TK4CPP::Utility::Value> {
	/**
	 * @brief Hash of a Value.
	 * @param v Value to hash.
	 * @return The hash value.
	 */
	std::size_t operator()(const TK4CPP::Utility::Value& v) const noexcept {
		using FA = TK4CPP::Utility::FileArtifact;
		return std::visit(TK4CPP::Utility::detail::overloaded{
			[](int i)                -> std::size_t { return std::hash<int>{}(i); },
			[](double d)             -> std::size_t { return std::hash<double>{}(d); },
			[](const std::string& s) -> std::size_t { return std::hash<std::string>{}(s); },
			[](const FA& f)          -> std::size_t {
				const std::size_t h1 = std::hash<std::string>{}(f.source_path().string());
				const std::size_t h2 = std::hash<std::string>{}(f.mime_type());
				return h1 ^ (h2 << 1);
			},
			}, v.raw());
	}

};
