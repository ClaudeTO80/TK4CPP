/**
 * @file Value.cpp
 * @brief Implementation of FileArtifact, Value and ValueFactory.
 * @details The class contracts, the ownership model and the state diagram are documented in Value.hpp. This file
 *          adds the implementation notes: which members can throw, which use the standard library directly, and
 *          where results depend on the state of the object.
 */

#include <TK4CPP/Utility/Value.hpp>

using namespace TK4CPP;
using namespace TK4CPP::Utility;
using namespace TK4CPP::Utility::detail;

    // ---- Constructors ------------------------------------------------

    // ------------------------------------------------------------------
    // "Path on disk" constructors - require an explicit std::filesystem::path
    // to avoid ambiguity with the text constructors.
    // ------------------------------------------------------------------

    /**
     * @brief Path on disk only; the file is not read.
     * @param src  Path of the file (moved).
     * @param mime MIME type (moved).
     */
    /// Only a path on disk (lazy: the file is not read immediately)
    FileArtifact::FileArtifact(std::filesystem::path src,
                          std::string           mime)
        : source_path_(std::move(src))
        , mime_type_(std::move(mime))
    {}

    // ------------------------------------------------------------------
    // "Buffer in memory" constructors - accept text or raw bytes.
    // const char* is disambiguated by a dedicated overload that wins over the
    // implicit conversions to path or string_view.
    // ------------------------------------------------------------------

    /**
     * @brief Buffer from a C string; delegates to the string_view constructor.
     * @param text Text, must not be null.
     * @param mime MIME type (moved).
     */
    /// Buffer from const char* - resolves the path vs string_view ambiguity
    FileArtifact::FileArtifact(const char* text, std::string mime)
        : FileArtifact(std::string_view{text}, std::move(mime))
    {}

    /**
     * @brief Buffer from a std::string; delegates to the string_view constructor.
     * @param text Text (its characters are copied).
     * @param mime MIME type (moved).
     */
    /// Buffer from std::string
    FileArtifact::FileArtifact(std::string text, std::string mime)
        : FileArtifact(std::string_view{text}, std::move(mime))
    {}

    /**
     * @brief Buffer from a text view: copies the characters into a new byte vector.
     * @details Uses one allocation and one memcpy. The text is not validated as UTF-8.
     * @param text Text to copy.
     * @param mime MIME type (moved).
     */
    /// Buffer from a text string (string_view - base constructor)
    FileArtifact::FileArtifact(std::string_view text, std::string mime)
        : mime_type_(std::move(mime))
    {
        Buffer buf(text.size());
        std::memcpy(buf.data(), text.data(), text.size());
        buffer_ = std::make_shared<Buffer>(std::move(buf));
    }

    /**
     * @brief Buffer that takes ownership of a byte vector (moved, no copy).
     * @param data Bytes.
     * @param mime MIME type (moved).
     */
    /// Buffer from a raw vector<byte>
    FileArtifact::FileArtifact(Buffer data, std::string mime)
        : mime_type_(std::move(mime))
        , buffer_(std::make_shared<Buffer>(std::move(data)))
    {}

    /**
     * @brief Buffer that copies a span of bytes.
     * @param data Bytes to copy.
     * @param mime MIME type (moved).
     */
    /// Buffer from span<const byte> (copies the data)
    FileArtifact::FileArtifact(std::span<const std::byte> data,
                 std::string               mime)
        : mime_type_(std::move(mime))
        , buffer_(std::make_shared<Buffer>(data.begin(), data.end()))
    {}

    /**
     * @brief Source path plus a buffer that is already available; the file is not read or checked.
     * @param src  Path (moved).
     * @param data Bytes (moved).
     * @param mime MIME type (moved).
     */
    /// Source path + buffer already available
    FileArtifact::FileArtifact(std::filesystem::path src, Buffer data,
                 std::string mime)
        : source_path_(std::move(src))
        , mime_type_(std::move(mime))
        , buffer_(std::make_shared<Buffer>(std::move(data)))
    {}

    // ---- Copy / Move ------------------------------------------------
    //
    // The buffer is shared (implicit copy-on-write semantics through shared_ptr).
    // A copy of FileArtifact shares the bytes until the first write.


    // ---- Query -------------------------------------------------------

    /**
     * @brief True if source_path_ is not empty.
     * @return The result of the non-empty test on the path.
     */
     bool FileArtifact::has_source()  const  noexcept { return !source_path_.empty(); }

    /**
     * @brief True if the buffer exists and holds at least one byte.
     * @return The result of the test on buffer_.
     */
     bool FileArtifact::has_buffer()  const  noexcept { return buffer_ && !buffer_->empty(); }

    /**
     * @brief True if the MIME type starts with "text/".
     * @return The result of the prefix test.
     */
     bool FileArtifact::is_text()     const  noexcept { return mime_type_.starts_with("text/"); }

    /**
     * @brief Which facets are present; see Mode in Value.hpp.
     * @return disk_and_mem if source and buffer are present, memory_only if only the buffer, otherwise disk_only.
     */
     FileArtifact::Mode FileArtifact::mode() const  noexcept {
        if (has_source() && has_buffer()) return Mode::disk_and_mem;
        if (has_buffer())                 return Mode::memory_only;
        return Mode::disk_only;
    }

    /**
     * @brief The source path.
     * @return A reference to source_path_.
     */
     const std::filesystem::path& FileArtifact::source_path() const  noexcept { return source_path_; }

    /**
     * @brief The MIME type.
     * @return A reference to mime_type_.
     */
     const std::string&           FileArtifact::mime_type()   const  noexcept { return mime_type_;   }

    /**
     * @brief Size in bytes: the buffer size if there is a buffer, otherwise the size reported by std::filesystem.
     * @details Without a buffer and without a source the result is 0.
     * @return The size.
     * @throws std::filesystem::filesystem_error if the file's size cannot be read (no error code is used).
     */
     std::size_t FileArtifact::size_bytes() const {
        if (has_buffer())  return buffer_->size();
        if (has_source())  return std::filesystem::file_size(source_path_);
        return 0;
    }

    // ---- Buffer access ------------------------------------------

    /**
     * @brief Reference to the buffer.
     * @return The buffer.
     * @throws FileError if there is no buffer in memory.
     */
     const FileArtifact::Buffer& FileArtifact::buffer() const {
        if (!has_buffer())
            throw FileError("FileArtifact::buffer() — nessun dato in memoria; chiama load() prima");
        return *buffer_;
    }

    /**
     * @brief span<const byte> view of the buffer.
     * @return The view.
     * @throws FileError if there is no buffer in memory.
     */
     std::span<const std::byte> FileArtifact::bytes() const {
        return buffer();
    }

    /**
     * @brief The buffer as a std::string (copy, no validation).
     * @return The text.
     * @throws FileError if there is no buffer in memory.
     */
     std::string FileArtifact::text() const {
        const auto& b = buffer();
        return std::string(reinterpret_cast<const char*>(b.data()), b.size());
    }

    // ---- I/O operations ---------------------------------------------

    /**
     * @brief Load source_path into the internal buffer.
     * @details Opens the file in binary mode at the end to take its size, seeks back to the start, and reads all bytes in one
     *          call. The new buffer replaces buffer_ only after the read succeeds.
     * @par Algorithm
     *      1. Fail if there is no source.
     *      2. Return at once if a buffer exists and force is false.
     *      3. Open the file at the end and take tellg() as the size. The result is not checked for -1.
     *      4. Seek to the start, allocate the buffer, and read all bytes.
     *      5. Replace buffer_ with the new buffer.
     * @param force If true, reload even if a buffer exists.
     * @throws FileError if source_path_ is empty, the file cannot be opened, or the read is short.
     */
    void FileArtifact::load(bool force) {
        if (!has_source())
            throw FileError("FileArtifact::load() — nessun source_path impostato");
        if (has_buffer() && !force)
            return; // già caricato

        std::ifstream ifs(source_path_, std::ios::binary | std::ios::ate);
        if (!ifs)
            throw FileError(std::format("FileArtifact::load() — impossibile aprire '{}'",
                                        source_path_.string()));
        const auto sz = static_cast<std::size_t>(ifs.tellg());
        ifs.seekg(0);

        auto buf = std::make_shared<Buffer>(sz);
        if (!ifs.read(reinterpret_cast<char*>(buf->data()),
                      static_cast<std::streamsize>(sz)))
            throw FileError(std::format("FileArtifact::load() — errore lettura '{}'",
                                        source_path_.string()));
        buffer_ = std::move(buf);
    }

    /**
     * @brief Release the buffer; keeps source_path_.
     * @details Replaces buffer_ with nullptr. Nothing is written to disk.
     */
    void FileArtifact::unload()  noexcept {
        buffer_.reset();
    }

    /**
     * @brief Write the buffer to dest, or to source_path_ when dest is absent.
     * @details Creates the parent directories with the throwing overload of std::filesystem::create_directories(), truncates
     *          the file, and writes the buffer with one write(). The stream closes when the function returns.
     * @par Algorithm
     *      1. Fail if there is no buffer.
     *      2. Choose the target (dest or source_path_); fail if it is empty.
     *      3. Create its parent directory if it has one.
     *      4. Open the file for binary truncate-write; fail if the open fails.
     *      5. Write the whole buffer; fail if the write reports an error.
     * @param dest Destination; if not set, source_path_ is used.
     * @throws FileError if there is no buffer, no target, the open fails, or the write fails.
     * @throws std::filesystem::filesystem_error if the parent directory cannot be created.
     */
    void FileArtifact::save(std::optional<std::filesystem::path> dest) const {
        if (!has_buffer())
            throw FileError("FileArtifact::save() — nessun dato in memoria da salvare");

        const auto& target = dest.has_value() ? *dest : source_path_;
        if (target.empty())
            throw FileError("FileArtifact::save() — nessuna destinazione specificata");

        // Create the intermediate directories if needed
        if (target.has_parent_path())
            std::filesystem::create_directories(target.parent_path());

        std::ofstream ofs(target, std::ios::binary | std::ios::trunc);
        if (!ofs)
            throw FileError(std::format("FileArtifact::save() — impossibile scrivere su '{}'",
                                        target.string()));
        if (!ofs.write(reinterpret_cast<const char*>(buffer_->data()),
                       static_cast<std::streamsize>(buffer_->size())))
            throw FileError(std::format("FileArtifact::save() — errore scrittura su '{}'",
                                        target.string()));
    }

    /**
     * @brief Copy the file from source_path_ to dest without passing through RAM.
     * @details Creates the parent directories, then calls std::filesystem::copy_file() with an error code, so a failed copy is
     *          reported as FileError rather than as a filesystem_error. The buffer, if any, is ignored.
     * @param dest    Destination path.
     * @param options Overwrite policy.
     * @throws FileError if source_path_ is empty or the copy fails.
     * @throws std::filesystem::filesystem_error if the parent directory cannot be created.
     */
    void FileArtifact::copy_to(const std::filesystem::path& dest,
                 std::filesystem::copy_options options) const
    {
        if (!has_source())
            throw FileError("FileArtifact::copy_to() — nessun source_path impostato");

        if (dest.has_parent_path())
            std::filesystem::create_directories(dest.parent_path());

        std::error_code ec;
        std::filesystem::copy_file(source_path_, dest, options, ec);
        if (ec)
            throw FileError(std::format("FileArtifact::copy_to() — copia '{}' → '{}' fallita: {}",
                                        source_path_.string(), dest.string(), ec.message()));
    }

    /**
     * @brief Save or copy depending on whether a buffer exists; see the declaration in Value.hpp.
     * @param dest Destination.
     * @throws FileError as save() or copy_to() does.
     */
    void FileArtifact::save_or_copy(const std::filesystem::path& dest) const {
        if (has_buffer())
            save(dest);
        else
            copy_to(dest);
    }

    /**
     * @brief Load source_path_ if needed and return its text.
     * @return The text of the buffer after the load.
     * @throws FileError as load() does.
     */
     std::string FileArtifact::load_text() {
        load();
        return text();
    }

    /**
     * @brief Replace the buffer with a copy of @p t.
     * @param t Text.
     */
    void FileArtifact::set_text(std::string_view t) {
        Buffer buf(t.size());
        std::memcpy(buf.data(), t.data(), t.size());
        buffer_ = std::make_shared<Buffer>(std::move(buf));
    }

    /**
     * @brief Replace the buffer with a copy of @p data.
     * @param data Bytes.
     */
    void FileArtifact::set_bytes(std::span<const std::byte> data) {
        buffer_ = std::make_shared<Buffer>(data.begin(), data.end());
    }

    // ---- Comparison --------------------------------------------------
    //
    // Identity is based on (source_path, mime_type).
    // Two FileArtifacts with the same path but different buffers are "equal"
    // as resource identity - a deliberate choice for use in variant/map.

    /**
     * @brief Identity equality on the path string and the MIME type.
     * @param rhs Object to compare with.
     * @return True if both are equal.
     */
     bool FileArtifact::operator==(const FileArtifact& rhs) const noexcept {
        return source_path_.string() == rhs.source_path_.string()
            && mime_type_            == rhs.mime_type_;
    }

    /**
     * @brief Three-way comparison: path string first, then MIME type.
     * @param rhs Object to compare with.
     * @return The strong ordering.
     */
     std::strong_ordering FileArtifact::operator<=>(const FileArtifact& rhs) const  noexcept {
        if (auto c = source_path_.string() <=> rhs.source_path_.string(); c != 0) return c;
        return mime_type_ <=> rhs.mime_type_;
    }

    // ---- Description ------------------------------------------------

    /**
     * @brief Diagnostic text; see to_string() in Value.hpp.
     * @return The text.
     * @throws std::filesystem::filesystem_error if the existence or size of the file cannot be determined.
     */
     std::string FileArtifact::to_string() const {
        const auto sz = has_buffer() ? buffer_->size()
                      : has_source() ? std::filesystem::exists(source_path_)
                                           ? std::filesystem::file_size(source_path_) : 0
                      : 0;

        return std::format("FileArtifact{{path='{}', mime='{}', size={}, buffered={}}}",
                           source_path_.string(), mime_type_, sz, has_buffer());
    }

    /**
     * @brief Stream insertion for FileArtifact; writes to_string().
     * @param os Output stream.
     * @param fa Object to write.
     * @return @p os.
     */
    std::ostream& TK4CPP::Utility::operator<<(std::ostream& os, const FileArtifact& fa) {
        return os << fa.to_string();
    }


    /**
     * @brief Construct from a raw variant (moved).
     * @param v The variant.
     */
    /// From the raw variant
    Value::Value(VariableValue v)  noexcept
        : data_(std::move(v)) {}

    /**
     * @brief Construct a string value from a C string.
     * @param s Null-terminated text.
     */
    /// From a C-string literal -> std::string
    Value::Value(const char* s)
        : data_(std::string(s)) {}


    /**
     * @brief Assign a C string as std::string.
     * @param s Null-terminated text.
     * @return *this.
     */
    Value& Value::operator=(const char* s) { data_ = std::string(s); return *this; }

    /**
     * @brief Zero-based index of the held alternative.
     * @return The variant index.
     */
     std::size_t Value::type_index() const  noexcept { return data_.index(); }

    /**
     * @brief Name of the held alternative.
     * @return "int", "double", "string" or "FileArtifact".
     */
     std::string Value::type_name() const  noexcept {
        return std::visit(detail::overloaded{
            [](int)                -> std::string { return "int"; },
            [](double)             -> std::string { return "double"; },
            [](const std::string&) -> std::string { return "string"; },
            [](const FileArtifact&)-> std::string { return "FileArtifact"; },
        }, data_);
    }


    /**
     * @brief Text form of the value; see to_string() in Value.hpp for the formats.
     * @return The text.
     * @throws std::filesystem::filesystem_error only through FileArtifact::to_string().
     */
     std::string Value::to_string() const {
        return std::visit(detail::overloaded{
            [](int v)                -> std::string { return std::to_string(v); },
            [](double v)             -> std::string { return std::format("{}", v); },
            [](const std::string& v) -> std::string { return v; },
            [](const FileArtifact& v)-> std::string { return v.to_string(); },
        }, data_);
    }

    /**
     * @brief The value as a double.
     * @return The number.
     * @throws ConversionError if the held alternative is a string or a FileArtifact.
     */
     double Value::to_double() const {
        return std::visit(detail::overloaded{
            [](int v)    -> double { return static_cast<double>(v); },
            [](double v) -> double { return v; },
            [](auto&&)   -> double { throw ConversionError("Value::to_double() — tipo non numerico"); },
        }, data_);
    }

    /**
     * @brief The value as an int.
     * @details A double is converted with static_cast<int>, which truncates towards zero and is undefined for values out of range or NaN.
     * @return The integer.
     * @throws ConversionError if the held alternative is a string or a FileArtifact.
     */
     int Value::to_int() const {
        return std::visit(detail::overloaded{
            [](int v)    -> int { return v; },
            [](double v) -> int { return static_cast<int>(v); },
            [](auto&&)   -> int { throw ConversionError("Value::to_int() — tipo non numerico"); },
        }, data_);
    }

    /**
     * @brief True if the value is falsy: 0, 0.0 or an empty string. A FileArtifact is never falsy.
     * @return The result.
     */
     bool Value::is_falsy() const noexcept {
        return std::visit(detail::overloaded{
            [](int v)                -> bool { return v == 0; },
            [](double v)             -> bool { return v == 0.0; },
            [](const std::string& v) -> bool { return v.empty(); },
            [](const FileArtifact&)  -> bool { return false; },
        }, data_);
    }

    /**
     * @brief Negation of is_falsy().
     * @return The result.
     */
     bool Value::is_truthy()  const  noexcept { return !is_falsy(); }

    /**
     * @brief True if the held alternative is int or double.
     * @return The result.
     */
     bool Value::is_numeric() const  noexcept { return holds<int>() || holds<double>(); }

    // ---- Comparison --------------------------------------------------

    /**
     * @brief Equality of the variants; see Value::operator== in Value.hpp.
     * @param rhs Value to compare with.
     * @return True if equal.
     */
     bool Value::operator==(const Value& rhs) const noexcept {
        return data_ == rhs.data_;
    }

    /**
     * @brief Partial ordering; see Value::operator<=> in Value.hpp.
     * @details Different alternatives are unordered. Same alternatives compare by their contents.
     * @param rhs Value to compare with.
     * @return The partial ordering.
     */
     std::partial_ordering Value::operator<=>(const Value& rhs) const noexcept {
        if (data_.index() != rhs.data_.index())
            return std::partial_ordering::unordered;

        return std::visit(detail::overloaded{
            [&](int lv) -> std::partial_ordering {
                return lv <=> std::get<int>(rhs.data_);
            },
            [&](double lv) -> std::partial_ordering {
                return lv <=> std::get<double>(rhs.data_);
            },
            [&](const std::string& lv) -> std::partial_ordering {
                return lv <=> std::get<std::string>(rhs.data_);
            },
            [&](const FileArtifact& lv) -> std::partial_ordering {
                const auto cmp = lv <=> std::get<FileArtifact>(rhs.data_);
                if (cmp == std::strong_ordering::less)    return std::partial_ordering::less;
                if (cmp == std::strong_ordering::greater) return std::partial_ordering::greater;
                return std::partial_ordering::equivalent;
            },
        }, data_);
    }

    // ---- Raw access ------------------------------------------------

    /**
     * @brief Const access to the variant.
     * @return A const reference to data_.
     */
     const VariableValue& Value::raw()       const noexcept { return data_; }

    /**
     * @brief Mutable access to the variant.
     * @return A reference to data_.
     */
           VariableValue& Value::raw()             noexcept { return data_; }

    /**
     * @brief Stream insertion for Value; writes to_string().
     * @param os Output stream.
     * @param v  Value to write.
     * @return @p os.
     */
    std::ostream& TK4CPP::Utility::operator<<(std::ostream& os, const Value& v) {
        return os << v.to_string();
    }



// ================================================================
//  ValueFactory
// ================================================================

   /**
    * @brief Shared Value holding a copy of a C string.
    * @param s Text.
    * @return The new shared Value.
    */
   std::shared_ptr<Value> ValueFactory::make_shared(const char* s) {
        return std::make_shared<Value>(std::string(s));
    }

   /**
    * @brief Shared Value from a variant (moved).
    * @param v The variant.
    * @return The new shared Value.
    */
   std::shared_ptr<Value> ValueFactory::make_shared(VariableValue v) {
        return std::make_shared<Value>(std::move(v));
    }

    /**
     * @brief Unique Value holding a copy of a C string.
     * @param s Text.
     * @return The new unique Value.
     */
    std::unique_ptr<Value> ValueFactory::make_unique(const char* s) {
        return std::make_unique<Value>(std::string(s));
    }

    // clone
    /**
     * @brief Copy of a Value (copy construction).
     * @param src Source value.
     * @return The copy.
     */
     Value ValueFactory::clone(const Value& src) { return src; }

    /**
     * @brief New shared Value copied from a shared one.
     * @param src Source pointer, may be null.
     * @return A new shared copy, or nullptr if @p src is null.
     */
     std::shared_ptr<Value> ValueFactory::clone_shared(const std::shared_ptr<Value>& src) {
        return src ? std::make_shared<Value>(*src) : nullptr;
    }
