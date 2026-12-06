// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Claudio

/**
 * @file Zip.cpp
 * @brief Implementation of the core layer declared in Zip.h.
 * @details
 * Each function is a thin layer over one or a few libzip calls. The implementation
 * notes below name the libzip call used, so that the behaviour documented in
 * Zip.h can be traced to its source. Everything here is private: the public
 * contract is in Zip.h.
 */

#include <ZipWrapper/Zip.h>

#include "Detail.h"

#include <cstdlib>
#include <cstring>
#include <fstream>

namespace Zip {

	/// @brief Implementation of errorMessage(): null-safe wrapper around `zip_strerror()`.
	std::string errorMessage(zip_t* archive) {
		if (!archive) return "libzip: null archive";
		const char* s = zip_strerror(archive);
		return s ? std::string{ s } : "libzip: unknown error";
	}

	/// @brief Implementation of throwArchiveError(): reads the code with `zip_get_error()`.
	/// @details Falls back to `ZIP_ER_INTERNAL` when no error is recorded or the handle is null.
	void throwArchiveError(zip_t* archive, std::string_view operation) {
		const zip_error_t* e = archive ? zip_get_error(archive) : nullptr;
		const int z = e ? zip_error_code_zip(e) : ZIP_ER_INTERNAL;
		const int sy = e ? zip_error_code_system(e) : 0;
		std::string msg(operation);
		msg += ": ";
		msg += errorMessage(archive);
		throw Exception(z, sy, std::move(msg));
	}

	/// @brief Implementation of throwFileError(): reads the code with `zip_file_get_error()`.
	/// @details The text comes from `zip_file_strerror()`, or from the archive when the
	/// file has none.
	void throwFileError(zip_t* archive, zip_file_t* file, std::string_view operation) {
		const char* s = file ? zip_file_strerror(file) : nullptr;
		std::string msg(operation);
		msg += ": ";
		msg += s ? s : errorMessage(archive).c_str();
		int z = ZIP_ER_INTERNAL;
		int sy = 0;
		if (file) {
			const zip_error_t* e = zip_file_get_error(file);
			if (e) {
				z = zip_error_code_zip(e);
				sy = zip_error_code_system(e);
			}
		}
		throw Exception(z, sy, std::move(msg));
	}

	/// @brief Implementation of passwordFromEnv().
	/// @details On POSIX systems the value comes from `std::getenv()`. On Windows it is read
	/// with `_wdupenv_s()` (MSVC) or `_wgetenv()` (MinGW) and converted to UTF-8 with
	/// `std::filesystem::path::u8string()`. Empty values are reported as absent.
	std::optional<std::string> passwordFromEnv(const char* variable) {
#if defined(_WIN32)
		const std::wstring name = std::filesystem::path(variable).wstring();
		std::wstring wide;

#if defined(_MSC_VER)
		// Visual Studio: use _wdupenv_s (the safe version, which allocates the buffer)
		wchar_t* buffer = nullptr;
		std::size_t length = 0;
		if (_wdupenv_s(&buffer, &length, name.c_str()) != 0 || !buffer)
			return std::nullopt;
		wide = buffer;
		std::free(buffer);
#else
		// MinGW and other Windows compilers: use _wgetenv (avoids a link error against msvcrt.dll)
		wchar_t* buffer = _wgetenv(name.c_str());
		if (!buffer)
			return std::nullopt;
		wide = buffer; // Non fare la free() su questo buffer!
#endif

		if (wide.empty()) return std::nullopt;
		const auto u8 = std::filesystem::path(wide).u8string();
		return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
#else
		// Unix-like systems (Linux, macOS)
		const char* value = std::getenv(variable);
		if (!value || !*value) return std::nullopt;
		return std::string(value);
#endif
	}

	/// @brief Free the libzip source if it is still owned (`zip_source_free()`).
	Source::~Source() { reset(); }

	/// @brief Move constructor: steal the raw handle and leave @p o empty.
	Source::Source(Source&& o) noexcept
		: source_(std::exchange(o.source_, nullptr)) {}

	/// @brief Move assignment: free the current source, then steal @p o's handle.
	Source& Source::operator=(Source&& o) noexcept {
		if (this != &o) {
			reset();
			source_ = std::exchange(o.source_, nullptr);
		}
		return *this;
	}

	/// @brief Implementation of Source::fromFile(): `zip_source_file_create()`.
	/// @details The UTF-8 path is passed to libzip. The file is not opened here.
	Source Source::fromFile(const std::filesystem::path& path, std::uint64_t start, std::int64_t length) {
		const std::string name = detail::toUtf8(path);
		zip_error_t ze;
		zip_error_init(&ze);
		Source s;
		s.source_ = zip_source_file_create(
			name.c_str(), start, static_cast<zip_int64_t>(length), &ze);
		if (!s.source_) detail::throwZipError(ze, "zip_source_file_create");
		zip_error_fini(&ze);
		return s;
	}

	/// @brief Implementation of Source::fromBuffer().
	/// @details Uses `zip_source_buffer_create()` with `freep = 1`. The copy made with
	/// `std::malloc()` belongs to libzip from then on; it is freed on the failure path here.
	Source Source::fromBuffer(std::span<const std::byte> data) {
		zip_error_t ze;
		zip_error_init(&ze);
		Source s;

		if (data.empty()) {
			s.source_ = zip_source_buffer_create(nullptr, 0, 0, &ze);
			if (!s.source_) detail::throwZipError(ze, "zip_source_buffer_create");
			zip_error_fini(&ze);
			return s;
		}

		// libzip reads the source later (during zip_close()), so the bytes
		// must outlive this call. freep = 1 hands the malloc'ed block to
		// libzip, which releases it when the source is destroyed.
		void* memory = std::malloc(data.size());
		if (!memory) {
			zip_error_fini(&ze);
			throw Exception(ZIP_ER_MEMORY, 0, "zip buffer allocation failed");
		}
		std::memcpy(memory, data.data(), data.size());

		s.source_ = zip_source_buffer_create(memory, data.size(), 1, &ze);
		if (!s.source_) {
			std::free(memory);
			detail::throwZipError(ze, "zip_source_buffer_create");
		}
		zip_error_fini(&ze);
		return s;
	}

	/// @brief Free the source if owned (`zip_source_free()`), then forget the handle.
	void Source::reset() noexcept {
		if (source_) zip_source_free(source_);
		source_ = nullptr;
	}

	/// @brief Store the handles; the File now owns @p file.
	File::File(zip_t* archive, zip_file_t* file)
		: archive_(archive), file_(file) {}

	/// @brief Close the file, ignoring errors, via reset().
	File::~File() { reset(); }

	/// @brief Move constructor: steal the handle and leave @p o closed.
	File::File(File&& o) noexcept
		: archive_(std::exchange(o.archive_, nullptr)), file_(std::exchange(o.file_, nullptr)) {}

	/// @brief Move assignment: reset this file, then steal @p o's handle.
	File& File::operator=(File&& o) noexcept {
		if (this != &o) {
			reset();
			archive_ = std::exchange(o.archive_, nullptr);
			file_ = std::exchange(o.file_, nullptr);
		}
		return *this;
	}

	/// @brief Implementation of File::read(): `zip_fread()`.
	/// @details An empty buffer returns 0 without calling libzip.
	std::size_t File::read(std::span<std::byte> buffer) {
		if (!file_) throw Exception(ZIP_ER_INVAL, 0, "read on closed ZIP file");
		if (buffer.empty()) return 0;
		const auto n = zip_fread(file_, buffer.data(), buffer.size());
		if (n < 0) throwFileError(archive_, file_, "zip_fread");
		return static_cast<std::size_t>(n);
	}

	/// @brief Implementation of File::readAll(): repeated read() into 64 KiB chunks.
	std::vector<std::byte> File::readAll() {
		if (!file_) throw Exception(ZIP_ER_INVAL, 0, "readAll on closed ZIP file");
		std::vector<std::byte> out;
		std::vector<std::byte> buffer(64 * 1024);
		for (;;) {
			const auto n = read(buffer);
			if (!n) break;
			out.insert(out.end(), buffer.begin(),
				buffer.begin() + static_cast<std::ptrdiff_t>(n));
		}
		return out;
	}

	/// @brief Implementation of File::seekable(): `zip_file_is_seekable()`.
	bool File::seekable() const {
		if (!file_) return false;
		const int r = zip_file_is_seekable(file_);
		if (r < 0) throwFileError(archive_, file_, "zip_file_is_seekable");
		return r != 0;
	}

	/// @brief Implementation of File::seek(): `zip_fseek()`.
	void File::seek(std::int64_t offset, int whence) {
		if (!file_) throw Exception(ZIP_ER_INVAL, 0, "seek on closed ZIP file");
		if (zip_fseek(file_, static_cast<zip_int64_t>(offset), whence) < 0)
			throwFileError(archive_, file_, "zip_fseek");
	}

	/// @brief Implementation of File::tell(): `zip_ftell()`.
	std::int64_t File::tell() const {
		if (!file_) throw Exception(ZIP_ER_INVAL, 0, "tell on closed ZIP file");
		const auto p = zip_ftell(file_);
		if (p < 0) throwFileError(archive_, file_, "zip_ftell");
		return static_cast<std::int64_t>(p);
	}

	/// @brief Implementation of File::close(): `zip_fclose()`.
	/// @details The handle is cleared before the code is checked, so a throw still
	/// leaves the object closed.
	void File::close() {
		if (!file_) return;
		const int r = zip_fclose(file_);
		file_ = nullptr;
		archive_ = nullptr;
		if (r != 0) throw Exception(r, 0, "zip_fclose failed");
	}

	/// @brief Close the file with `zip_fclose()`, ignoring its result.
	void File::reset() noexcept {
		if (file_) zip_fclose(file_);
		file_ = nullptr;
		archive_ = nullptr;
	}

	/// @brief Discard uncommitted changes (`zip_discard()`) and release the archive.
	Archive::~Archive() { discardNoThrow(); }

	/// @brief Move constructor: steal handle, path, state and callbacks; @p o is left closed.
	Archive::Archive(Archive&& o) noexcept
		: archive_(std::exchange(o.archive_, nullptr)), path_(std::move(o.path_)), closed_(std::exchange(o.closed_, false)), callbacks_(std::move(o.callbacks_)) {}

	/// @brief Move assignment: discard this archive, then steal @p o's state.
	Archive& Archive::operator=(Archive&& o) noexcept {
		if (this != &o) {
			discardNoThrow();
			archive_ = std::exchange(o.archive_, nullptr);
			path_ = std::move(o.path_);
			closed_ = std::exchange(o.closed_, false);
			callbacks_ = std::move(o.callbacks_);
		}
		return *this;
	}

	/// @brief Implementation of Archive::open(): forwards to the private constructor with
	/// nativeOpenFlags(flags).
	Archive Archive::open(const std::filesystem::path& path, OpenFlag flags) {
		return Archive(path, nativeOpenFlags(flags));
	}

	/// @brief Implementation of Archive::create(): `ZIP_CREATE | ZIP_TRUNCATE`.
	Archive Archive::create(const std::filesystem::path& path) {
		return Archive(path, ZIP_CREATE | ZIP_TRUNCATE);
	}

	/// @brief Implementation of Archive::size(): `zip_get_num_entries()` with flags 0,
	/// which counts entries removed but not yet committed.
	std::size_t Archive::size() const {
		ensureOpen();
		return static_cast<std::size_t>(zip_get_num_entries(archive_, 0));
	}

	/// @brief Implementation of Archive::find(): `zip_name_locate()` with `ZIP_FL_ENC_UTF_8`.
	/// @details Only `ZIP_ER_NOENT` maps to `std::nullopt`; other errors throw.
	std::optional<std::size_t> Archive::find(std::string_view name) const {
		ensureOpen();
		std::string n(name);
		const auto i = zip_name_locate(archive_, n.c_str(), ZIP_FL_ENC_UTF_8);
		if (i < 0) {
			const auto* e = zip_get_error(archive_);
			if (e && zip_error_code_zip(e) == ZIP_ER_NOENT)
				return std::nullopt;
			throwArchiveError(archive_, "zip_name_locate");
		}
		return static_cast<std::size_t>(i);
	}

	/// @brief Implementation of Archive::entry(index): range check, then an Entry handle.
	Entry Archive::entry(std::size_t index) {
		ensureOpen();
		if (index >= size())
			throw Exception(ZIP_ER_INVAL, 0, "ZIP entry index out of range");
		return Entry(this, index);
	}

	/// @brief Implementation of Archive::entry(name): find(), then an Entry handle.
	Entry Archive::entry(std::string_view name) {
		const auto i = find(name);
		if (!i) throw Exception(ZIP_ER_NOENT, 0, "ZIP entry not found: " + std::string(name));
		return Entry(this, *i);
	}

	/// @brief Implementation of Archive::add(buffer): copies into a Source, then addSource().
	std::size_t Archive::add(std::string_view name, std::span<const std::byte> data, bool overwrite) {
		ensureOpen();
		auto source = Source::fromBuffer(data);
		return addSource(name, source, overwrite);
	}

	/// @brief Implementation of Archive::addFile(): a file Source, read at close().
	std::size_t Archive::addFile(std::string_view name, const std::filesystem::path& file, bool overwrite) {
		ensureOpen();
		auto source = Source::fromFile(file);
		return addSource(name, source, overwrite);
	}

	/// @brief Implementation of Archive::add(Source&&): hands the source to addSource().
	std::size_t Archive::add(std::string_view name, Source&& source, bool overwrite) {
		ensureOpen();
		return addSource(name, source, overwrite);
	}

	/// @brief Implementation of Archive::replace(): buffer Source, then replaceSource().
	void Archive::replace(std::size_t index, std::span<const std::byte> data) {
		ensureOpen();
		auto source = Source::fromBuffer(data);
		replaceSource(index, source);
	}

	/// @brief Implementation of Archive::replaceFile(): file Source, then replaceSource().
	void Archive::replaceFile(std::size_t index, const std::filesystem::path& file) {
		ensureOpen();
		auto source = Source::fromFile(file);
		replaceSource(index, source);
	}

	/// @brief Implementation of Archive::remove(): `zip_delete()`; the removal is committed by close().
	void Archive::remove(std::size_t index) {
		ensureOpen();
		if (zip_delete(archive_, static_cast<zip_uint64_t>(index)) < 0)
			throwArchiveError(archive_, "zip_delete");
	}

	/// @brief Implementation of Archive::rename(): `zip_file_rename()` with `ZIP_FL_ENC_UTF_8`.
	void Archive::rename(std::size_t index, std::string_view newName) {
		ensureOpen();
		std::string n(newName);
		if (zip_file_rename(archive_, index, n.c_str(), ZIP_FL_ENC_UTF_8) < 0)
			throwArchiveError(archive_, "zip_file_rename");
	}

	/// @brief Implementation of Archive::mkdir(): appends '/' if missing, then `zip_dir_add()`.
	void Archive::mkdir(std::string_view name) {
		ensureOpen();
		std::string n(name);
		if (!n.ends_with('/')) n.push_back('/');
		if (zip_dir_add(archive_, n.c_str(), ZIP_FL_ENC_UTF_8) < 0)
			throwArchiveError(archive_, "zip_dir_add");
	}

	/// @brief Implementation of Archive::setCompression(): range-checks the level, then
	/// `zip_set_file_compression()`.
	void Archive::setCompression(std::size_t index, Compression method, unsigned level) {
		ensureOpen();
		if (level > 9)
			throw Exception(ZIP_ER_INVAL, 0, "compression level must be 0..9");
		if (zip_set_file_compression(archive_, index,
			static_cast<zip_int32_t>(method),
			static_cast<zip_uint32_t>(level)) < 0)
			throwArchiveError(archive_, "zip_set_file_compression");
	}

	/// @brief Implementation of Archive::setEncryption(): `zip_file_set_encryption()`.
	/// @details For Encryption::None the password pointer is null.
	void Archive::setEncryption(std::size_t index, Encryption method, std::string_view password) {
		ensureOpen();
		const std::string p(password);
		const char* pw = method == Encryption::None ? nullptr : p.c_str();
		if (zip_file_set_encryption(
			archive_, index, static_cast<zip_uint16_t>(method), pw) < 0)
			throwArchiveError(archive_, "zip_file_set_encryption");
	}

	/// @brief Implementation of Archive::compressionSupported(): `zip_compression_method_supported()`.
	bool Archive::compressionSupported(Compression method, bool compress) {
		return zip_compression_method_supported(
			static_cast<zip_int32_t>(method), compress ? 1 : 0) != 0;
	}

	/// @brief Implementation of Archive::encryptionSupported(): `zip_encryption_method_supported()`.
	bool Archive::encryptionSupported(Encryption method, bool encrypt) {
		return zip_encryption_method_supported(
			static_cast<zip_uint16_t>(method), encrypt ? 1 : 0) != 0;
	}

	/// @brief Implementation of Archive::supportedCompressions(): probes each known method in order.
	std::vector<Compression> Archive::supportedCompressions(bool compress) {
		std::vector<Compression> out;
		for (const auto m : { Compression::Store, Compression::Deflate,
							 Compression::BZip2, Compression::Lzma,
							 Compression::Zstd })
			if (compressionSupported(m, compress)) out.push_back(m);
		return out;
	}

	/// @brief Implementation of Archive::supportedEncryptions(): probes each known method in order.
	std::vector<Encryption> Archive::supportedEncryptions(bool encrypt) {
		std::vector<Encryption> out;
		for (const auto m : { Encryption::AES128, Encryption::AES192,
							 Encryption::AES256, Encryption::Traditional })
			if (encryptionSupported(m, encrypt)) out.push_back(m);
		return out;
	}

	/// @brief Implementation of Archive::libzipVersion(): `zip_libzip_version()`.
	std::string_view Archive::libzipVersion() noexcept {
		const char* v = zip_libzip_version();
		return v ? std::string_view{ v } : std::string_view{ "unknown" };
	}

	/// @brief Implementation of Archive::openEntry(index): `zip_fopen_index()` with flags 0.
	File Archive::openEntry(std::size_t index) {
		ensureOpen();
		auto* f = zip_fopen_index(archive_, index, 0);
		if (!f) throwArchiveError(archive_, "zip_fopen_index");
		return File(archive_, f);
	}

	/// @brief Implementation of Archive::openEntry(name): find(), then openEntry(index).
	File Archive::openEntry(std::string_view name) {
		const auto i = find(name);
		if (!i) throw Exception(ZIP_ER_NOENT, 0, "ZIP entry not found: " + std::string(name));
		return openEntry(*i);
	}

	/// @brief Implementation of Archive::openEntryEncrypted(): `zip_fopen_index_encrypted()`.
	File Archive::openEntryEncrypted(std::size_t index, std::string_view password) {
		ensureOpen();
		const std::string p(password);
		auto* f = zip_fopen_index_encrypted(archive_, index, 0, p.c_str());
		if (!f) throwArchiveError(archive_, "zip_fopen_index_encrypted");
		return File(archive_, f);
	}

	/// @brief Implementation of Archive::extractAll(): sequential Entry::extract() calls.
	void Archive::extractAll(const std::filesystem::path& destination, ExtractOptions options) {
		ensureOpen();
		const std::size_t n = size();
		for (std::size_t i = 0; i < n; ++i)
			entry(i).extract(destination, options);
	}

	/// @brief Implementation of Archive::copyFrom(): `zip_source_zip_file()` plus `zip_file_add()`.
	/// @details The source is freed if the add fails. Data is read at close().
	std::size_t Archive::copyFrom(Archive& source, std::size_t sourceIndex, std::string_view destinationName, bool overwrite) {
		ensureOpen();
		source.ensureOpen();
		auto* zs = zip_source_zip_file(
			archive_, source.archive_, sourceIndex, 0, 0,
			detail::kLengthToEnd, nullptr);
		if (!zs) throwArchiveError(archive_, "zip_source_zip_file");

		zip_flags_t flags = ZIP_FL_ENC_UTF_8;
		if (overwrite) flags |= ZIP_FL_OVERWRITE;
		const std::string n(destinationName);
		const auto r = zip_file_add(archive_, n.c_str(), zs, flags);
		if (r < 0) {
			zip_source_free(zs);
			throwArchiveError(archive_, "zip_file_add(copyFrom)");
		}
		return static_cast<std::size_t>(r);
	}

	/// @brief Implementation of Archive::close(): `zip_close()`.
	/// @details A callback exception stored in CallbackState takes precedence over
	/// libzip's generic cancellation error. The archive is marked closed only on success.
	void Archive::close() {
		ensureOpen();
		if (zip_close(archive_) < 0) {
			// An exception thrown by the progress callback takes precedence
			// over libzip's generic "operation cancelled" error.
			if (callbacks_ && callbacks_->error)
				std::rethrow_exception(std::exchange(callbacks_->error, nullptr));
			throwArchiveError(archive_, "zip_close");
		}
		archive_ = nullptr;
		closed_ = true;
		callbacks_.reset();
	}

	/// @brief Implementation of Archive::setProgressCallback(): registers the progress and
	/// cancel trampolines with a CallbackState owned by the archive.
	void Archive::setProgressCallback(std::function<bool(double)> callback, double precision) {
		ensureOpen();
		if (!callback) {
			zip_register_progress_callback_with_state(archive_, 0.0, nullptr, nullptr, nullptr);
			zip_register_cancel_callback_with_state(archive_, nullptr, nullptr, nullptr);
			callbacks_.reset();
			return;
		}
		auto state = std::make_unique<detail::CallbackState>();
		state->progress = std::move(callback);
		if (zip_register_progress_callback_with_state(
			archive_, precision, &detail::progressTrampoline, nullptr, state.get()) < 0 ||
			zip_register_cancel_callback_with_state(
				archive_, &detail::cancelTrampoline, nullptr, state.get()) < 0)
			throwArchiveError(archive_, "zip_register_*_callback_with_state");
		callbacks_ = std::move(state);
	}

	/// @brief Implementation of Archive::setDefaultPassword(): `zip_set_default_password()`;
	/// an empty string is passed as null, which clears it.
	void Archive::setDefaultPassword(std::string_view password) {
		ensureOpen();
		const std::string p(password);
		if (zip_set_default_password(archive_, p.empty() ? nullptr : p.c_str()) < 0)
			throwArchiveError(archive_, "zip_set_default_password");
	}

	/// @brief Forwards to discardNoThrow().
	void Archive::discard() noexcept { discardNoThrow(); }

	/// @brief Private constructor used by open() and create(): `zip_open()`, then a
	/// throw on failure.
	Archive::Archive(const std::filesystem::path& path, int flags)
		: path_(path) {
		const std::string u8 = detail::toUtf8(path);
		int error = ZIP_ER_OK;
		archive_ = zip_open(u8.c_str(), flags, &error);
		if (!archive_) {
			zip_error_t ze;
			zip_error_init_with_code(&ze, error);
			detail::throwZipError(ze, "zip_open");
		}
	}

	/// @brief Throw `ZIP_ER_INVAL` unless the handle is non-null and not marked closed.
	void Archive::ensureOpen() const {
		if (!archive_ || closed_)
			throw Exception(ZIP_ER_INVAL, 0, "ZIP archive is closed");
	}

	/// @brief Release the source and give it to `zip_file_add()`; free it if that fails.
	std::size_t Archive::addSource(std::string_view name, Source& source, bool overwrite) {
		if (!source.valid())
			throw Exception(ZIP_ER_INVAL, 0, "invalid ZIP source");
		const std::string n(name);
		zip_flags_t flags = ZIP_FL_ENC_UTF_8;
		if (overwrite) flags |= ZIP_FL_OVERWRITE;
		auto* raw = source.release();
		const auto r = zip_file_add(archive_, n.c_str(), raw, flags);
		if (r < 0) {
			zip_source_free(raw);
			throwArchiveError(archive_, "zip_file_add");
		}
		return static_cast<std::size_t>(r);
	}

	/// @brief Release the source and give it to `zip_file_replace()`; free it if that fails.
	void Archive::replaceSource(std::size_t index, Source& source) {
		if (!source.valid())
			throw Exception(ZIP_ER_INVAL, 0, "invalid ZIP source");
		auto* raw = source.release();
		if (zip_file_replace(archive_, index, raw, ZIP_FL_ENC_UTF_8) < 0) {
			zip_source_free(raw);
			throwArchiveError(archive_, "zip_file_replace");
		}
	}

	/// @brief Call `zip_discard()` if open, clear the handle, and drop callbacks after
	/// the discard: libzip may still call them until then.
	void Archive::discardNoThrow() noexcept {
		if (archive_) zip_discard(archive_);
		archive_ = nullptr;
		closed_ = true;
		callbacks_.reset();  // after zip_discard: libzip may call it until then
	}

	/// @brief Implementation of Entry::stat(): `zip_stat_index()`, copying only the fields
	/// libzip marks valid.
	Stat Entry::stat() const {
		if (!archive_) throw Exception(ZIP_ER_INVAL, 0, "invalid ZIP entry");
		archive_->ensureOpen();
		zip_stat_t s;
		zip_stat_init(&s);
		if (zip_stat_index(archive_->archive_, index_, 0, &s) < 0)
			throwArchiveError(archive_->archive_, "zip_stat_index");

		Stat r;
		if (s.valid & ZIP_STAT_NAME) r.name = s.name ? s.name : "";
		if (s.valid & ZIP_STAT_INDEX) r.index = s.index;
		if (s.valid & ZIP_STAT_SIZE) r.size = s.size;
		if (s.valid & ZIP_STAT_COMP_SIZE) r.compressedSize = s.comp_size;
		if (s.valid & ZIP_STAT_MTIME) r.modificationTime = static_cast<std::int64_t>(s.mtime);
		if (s.valid & ZIP_STAT_CRC) r.crc = s.crc;
		if (s.valid & ZIP_STAT_COMP_METHOD) r.compressionMethod = s.comp_method;
		if (s.valid & ZIP_STAT_ENCRYPTION_METHOD) r.encryptionMethod = s.encryption_method;
		if (s.valid & ZIP_STAT_FLAGS) r.flags = s.flags;
		r.directory = !r.name.empty() && r.name.back() == '/';
		return r;
	}

	/// @brief Implementation of Entry::open(): forwards to Archive::openEntry(index).
	File Entry::open() const {
		if (!archive_) throw Exception(ZIP_ER_INVAL, 0, "invalid ZIP entry");
		return archive_->openEntry(index_);
	}

	/// @brief Implementation of Entry::openEncrypted(): forwards to openEntryEncrypted().
	File Entry::openEncrypted(std::string_view password) const {
		if (!archive_) throw Exception(ZIP_ER_INVAL, 0, "invalid ZIP entry");
		return archive_->openEntryEncrypted(index_, password);
	}

	/// @brief Implementation of Entry::readAll(): `open().readAll()`.
	std::vector<std::byte> Entry::readAll() const {
		return open().readAll();
	}

	/// @brief Implementation of Entry::extract(). The steps and their order are listed
	/// in the Algorithm section of the declaration in Zip.h.
	/// @details Path checks run before any file system change. The target is opened
	/// only after the member opened successfully, so a wrong password does not touch an
	/// existing file. The catch block removes a partially written target.
	void Entry::extract(const std::filesystem::path& destination, ExtractOptions options) const {
		namespace fs = std::filesystem;
		if (!archive_) throw Exception(ZIP_ER_INVAL, 0, "invalid ZIP entry");

		const Stat st = stat();
		const fs::path relative = detail::fromUtf8(st.name);

		if (options.rejectUnsafePaths) {
			if (relative.empty() || relative.is_absolute() ||
				relative.has_root_name() || relative.has_root_directory())
				throw Exception(ZIP_ER_INVAL, 0, "unsafe absolute ZIP path: " + st.name);

			for (const auto& part : relative) {
				if (part == "..")
					throw Exception(ZIP_ER_INVAL, 0, "unsafe traversal ZIP path: " + st.name);
			}
		}

		const fs::path target = destination / relative;

		if (options.rejectUnsafePaths) {
			// weakly_canonical() resolves symlinks in every existing component,
			// so a pre-existing link pointing outside the destination is caught
			// here, before anything is created or written.
			const fs::path root = fs::weakly_canonical(destination);
			const fs::path resolved = fs::weakly_canonical(target);
			if (!detail::isInside(root, resolved))
				throw Exception(ZIP_ER_INVAL, 0, "ZIP path escapes destination: " + st.name);
		}

		if (st.directory) {
			fs::create_directories(target);
			return;
		}

		if (options.createDirectories && target.has_parent_path())
			fs::create_directories(target.parent_path());

		if (!options.overwrite && fs::exists(fs::symlink_status(target)))
			throw Exception(ZIP_ER_EXISTS, 0, "destination exists: " + target.string());

		// Open the member before touching the target, so a wrong password does
		// not truncate an existing file.
		File file = options.password ? openEncrypted(*options.password) : open();

		std::ofstream out(target, std::ios::binary | std::ios::trunc);
		if (!out)
			throw Exception(ZIP_ER_OPEN, 0, "cannot open extraction target: " + target.string());

		try {
			std::vector<std::byte> buffer(128 * 1024);
			for (;;) {
				const auto n = file.read(buffer);
				if (!n) break;
				out.write(reinterpret_cast<const char*>(buffer.data()),
					static_cast<std::streamsize>(n));
				if (!out)
					throw Exception(ZIP_ER_WRITE, 0, "write failed: " + target.string());
			}
			out.close();
			if (out.fail())
				throw Exception(ZIP_ER_WRITE, 0, "close failed: " + target.string());
			file.close();  // reports CRC / decryption errors
		}
		catch (...) {
			out.close();
			std::error_code ec;
			fs::remove(target, ec);  // do not leave a truncated file behind
			throw;
		}
	}

} // namespace Zip
