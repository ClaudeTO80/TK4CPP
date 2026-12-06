/**
 * @file FileHandler.cpp
 * @brief Implementation of the static FileHandler methods.
 * @details Each method is documented with its declaration in FileHandler.h. This file adds the error paths: most methods
 *          catch std::filesystem::filesystem_error and turn it into a result value, but some non-ec overloads let the
 *          exception escape (see the warnings in FileHandler.h).
 */
#include <string>
#include <vector>
#include <iostream>
#include <sstream>
#include <fstream>
#include <filesystem>
#include "TK4CPP/Utility/FileHandler.h"

#include <system_error>

using namespace TK4CPP;
using namespace TK4CPP::Utility;

/**
 * @brief Text overload of exists(); see FileHandler.h.
 * @param path Path as text.
 * @return True if the path exists.
 */
bool FileHandler::exists(const std::string& path)
{
	return exists(std::filesystem::path(path));
}
/**
 * @brief Path overload of exists(); throws on error, as documented in FileHandler.h.
 * @param path Path to check.
 * @return True if the path exists.
 */
bool FileHandler::exists(const std::filesystem::path& path)
{
	return std::filesystem::exists(path);
}

/**
 * @brief Text overload of isFile(); errors are swallowed and yield false.
 * @param path Path as text.
 * @return True if the path is a regular file.
 */
bool FileHandler::isFile(const std::string& path) {
	std::error_code ec;
	return std::filesystem::is_regular_file(std::filesystem::path(path), ec);
}

/**
 * @brief Path overload of isFile(); may throw std::filesystem::filesystem_error.
 * @param path Path to test.
 * @return True if the path is a regular file.
 */
bool FileHandler::isFile(const std::filesystem::path& path) {
	return std::filesystem::is_regular_file(path);
}

/**
 * @brief Join two path fragments with operator/; see concatNames() in FileHandler.h.
 * @param parent Leading part.
 * @param child  Trailing part.
 * @return parent / child.
 */
std::filesystem::path FileHandler::concatNames(const std::filesystem::path& parent, const std::filesystem::path& child)
{
	return parent / child;
}

/**
 * @brief Absolute form of a path; returns the input on error.
 * @details Calls std::filesystem::absolute() inside a try block and returns the input text if it throws.
 * @param path Relative or absolute path.
 * @return The absolute path as text, or @p path unchanged.
 */
std::string FileHandler::getFullName(const std::string& path) {
	try {
		return std::filesystem::absolute(path).string();
	}
	catch (const std::filesystem::filesystem_error&) {
		return path;
	}
}

/**
 * @brief File name of a path; see getFileName() in FileHandler.h.
 * @param path Path to examine.
 * @return The file name, or an empty string.
 */
std::string FileHandler::getFileName(const std::filesystem::path& path)
{
	std::string empty("");
	return path.has_filename() ? path.filename().string() : empty;
}

/**
 * @brief Text overload of getFileName().
 * @param path Path as text.
 * @return The file name, or an empty string.
 */
std::string FileHandler::getFileName(const std::string& path)
{
	return getFileName(std::filesystem::path(path));
}

/**
 * @brief Extension of a path, including the dot; see getExtension() in FileHandler.h.
 * @param path Path to examine.
 * @return The extension, or an empty string.
 */
std::string FileHandler::getExtension(const std::filesystem::path& path)
{
	std::string empty("");
	return path.has_extension() ? path.extension().string() : empty;
}

/**
 * @brief Text overload of getExtension().
 * @param path Path as text.
 * @return The extension, or an empty string.
 */
std::string FileHandler::getExtension(const std::string& path)
{
	return getExtension(std::filesystem::path(path));
}

/**
 * @brief Binary-unit size text; see sizeToString() in FileHandler.h for the algorithm.
 * @details The unit table is scanned from EB down to KB. The first divisor not larger than @p size is used, and the
 *          value is written through a std::stringstream with the default precision.
 * @param size Size in bytes.
 * @return The formatted text.
 */
std::string FileHandler::sizeToString(unsigned long long size)
{
	struct Unit { unsigned long long divisor; const char* label; };
	static constexpr Unit units[] = {
		{ m_EB, m_EBStr }, { m_PB, m_PBStr }, { m_TB, m_TBStr },
		{ m_GB, m_GBStr }, { m_MB, m_MBStr }, { m_KB, m_KBStr },
	};

	std::stringstream ss;
	for (const auto& unit : units) {
		if (size >= unit.divisor) {
			ss << 1. * size / unit.divisor << " " << unit.label;
			return ss.str();
		}
	}
	ss << size << " " << m_BStr;
	return ss.str();
}

/**
 * @brief Text overload of writeStringToFile(); delegates to the path overload.
 * @param path     Path as text.
 * @param content  Data to write.
 * @param behavior Action when the file exists.
 * @return The name written, or an empty path.
 */
std::filesystem::path FileHandler::writeStringToFile(const std::string& path, const std::string& content, WriteBehavior behavior) {
	return writeStringToFile(std::filesystem::path(path), content, behavior);
}

/**
 * @brief Write a string to a file, with the WriteBehavior policy for an existing file.
 * @details Opens the target in binary truncate mode and writes through robustWrite(). For RenameExisting and RenameNew the
 *          suffixed name is generated by generateSuffixedName().
 * @par Algorithm
 *      1. If the file does not exist, go to step 5.
 *      2. Overwrite: continue to step 5.
 *      3. RenameExisting: move the existing file to the first free suffixed name (moveFile); on failure return an empty path.
 *         Continue to step 5.
 *      4. RenameNew: write the content to the first free suffixed name and return that name (or an empty path on failure).
 *         Skip: return an empty path without writing.
 *      5. Open the original path for writing (truncating), write the content through robustWrite(), and return the path.
 * @par Complexity
 *      O(n) in the content length, plus one existence test per candidate suffix.
 * @param path     Target path.
 * @param content  Data to write.
 * @param behavior Action when the file exists.
 * @return The name that holds the data, or an empty path on failure or when skipped.
 */
std::filesystem::path FileHandler::writeStringToFile(const std::filesystem::path& path, const std::string& content, WriteBehavior behavior) {
	namespace fs = std::filesystem;
	fs::path filePath(path);

	auto fileExists = fs::exists(filePath);

	// Helper to generate a new file name with _ddd suffix
	auto generateSuffixedName = [](const fs::path& basePath) -> fs::path {
		fs::path dir = basePath.parent_path();
		std::string stem = basePath.stem().string();
		std::string ext = basePath.extension().string();
		int counter = 1;
		fs::path candidate;
		do {
			char suffix[16];
			std::snprintf(suffix, sizeof(suffix), "_%03d", counter++);
			candidate = dir / (stem + suffix + ext);
		} while (fs::exists(candidate));
		return candidate;
		};

	if (fileExists) {
		switch (behavior) {
		case WriteBehavior::Overwrite:
			break; // Proceed to overwrite
		case WriteBehavior::RenameExisting: {
			// Use FileHandler::exists to check that the file exists
			if (FileHandler::exists(filePath.string())) {
				fs::path newName = generateSuffixedName(filePath);
				// Use FileHandler::moveFile to rename the existing file
				if (!FileHandler::moveFile(filePath.string(), newName.string()).first) {
					return ""; // Fallito il rename
				}
			}
			break;
		}
		case WriteBehavior::RenameNew: {
			fs::path newName = generateSuffixedName(filePath);
			std::ofstream ofs(newName.string(), std::ios::out | std::ios::trunc | std::ios::binary);
			if (!ofs) return "";
			if (!robustWrite(ofs, content)) return "";
			return newName.string();
		}
		case WriteBehavior::Skip:
			return ""; // Do not write
		}
	}

	// Write to the original path
	std::ofstream ofs(path, std::ios::out | std::ios::trunc | std::ios::binary);
	if (!ofs) return "";
	if (!robustWrite(ofs, content)) return "";
	return path;
}

/**
 * @brief Write @p content to @p ofs and turn every failure into a false result.
 * @details Sets the exception mask to failbit|badbit (this is a persistent side effect on the stream) and inserts the
 *          content. Each kind of exception is caught, a message is written to std::cerr, and false is returned.
 * @param ofs     Open output stream.
 * @param content Data to write.
 * @return True if the insertion completed.
 */
bool FileHandler::robustWrite(std::ofstream& ofs, const std::string& content) {
	try {
		ofs.exceptions(std::ofstream::failbit | std::ofstream::badbit);
		ofs << content;
		return true;
	}
	catch (const std::ios_base::failure& ex) {
		std::cerr << "File write error: " << ex.what() << std::endl;
	}
	catch (const std::bad_alloc& ex) {
		std::cerr << "Memory allocation error during file write: " << ex.what() << std::endl;
	}
	catch (const std::exception& ex) {
		std::cerr << "Unexpected error during file write: " << ex.what() << std::endl;
	}
	catch (...) {
		std::cerr << "Unknown error during file write." << std::endl;
	}
	return false;
}
/**
 * @brief Read a whole file as text; returns "" if it cannot be opened (and also for an empty file).
 * @param path File to read.
 * @return The content, or an empty string.
 */
std::string FileHandler::readStringFromFile(const std::string& path) {
	std::ifstream ifs(path, std::ios::in | std::ios::binary);
	if (!ifs) return "";
	std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
	return content;
}

/**
 * @brief Read a whole file into a byte vector; see readByteFromFile() in FileHandler.h for the algorithm.
 * @param path File to read.
 * @return The bytes (empty vector for an empty file), or nullptr on failure.
 */
std::shared_ptr<std::vector<std::byte>> FileHandler::readByteFromFile(const std::string& path)
{
	if (path.empty()) return nullptr;

	std::ifstream ifs(path, std::ios::binary | std::ios::ate);
	if (!ifs) return nullptr;

	const auto endPos = ifs.tellg();
	if (endPos < 0) return nullptr;

	const auto sz = static_cast<std::size_t>(endPos);
	ifs.seekg(0, std::ios::beg);
	if (!ifs) return nullptr;

	auto buf = std::make_shared<std::vector<std::byte>>(sz);
	if (sz == 0) return buf;

	if (!ifs.read(reinterpret_cast<char*>(buf->data()),
		static_cast<std::streamsize>(sz)))
		return nullptr; // Return nullptr on read failure

	return buf;
}

/**
 * @brief Names of the regular files directly inside a folder; see listFiles() in FileHandler.h.
 * @details Uses range-for over directory_iterator inside a try block. An exception stops the iteration, and the names
 *          found so far are returned.
 * @param folderPath Folder to list.
 * @return The file names, possibly partial.
 */
std::vector<std::string> FileHandler::listFiles(const std::string& folderPath)
{
	std::vector<std::string> files;
	try {
		std::filesystem::path dirPath(folderPath);
		if (!std::filesystem::exists(dirPath) || !std::filesystem::is_directory(dirPath))
			return files;

		for (const auto& entry : std::filesystem::directory_iterator(dirPath)) {
			if (entry.is_regular_file()) {
				files.push_back(entry.path().filename().string());
			}
		}
	}
	catch (const std::filesystem::filesystem_error&) {
		// Ignore errors, return empty vector
	}
	return files;
}

/**
 * @brief Text overload of removeFile(); rejects an empty path before delegating.
 * @param filePath File path as text.
 * @return (success, message).
 */
std::pair<bool, std::string> FileHandler::removeFile(const std::string& filePath)
{
	// Validate input path
	if (filePath.empty()) {
		return { false, "File path is empty." };
	}
	return removeFile(std::filesystem::path(filePath));
}

/**
 * @brief Remove one regular file; never throws.
 * @details Checks in this order: empty path, existence, regular file. Then calls std::filesystem::remove(). Every
 *          std::filesystem_error and every other exception is caught and written into the message.
 * @param filePath File to remove.
 * @return (true, "") on success; (false, message) otherwise.
 */
std::pair<bool, std::string> FileHandler::removeFile(const std::filesystem::path& filePath)
{
	std::pair<bool, std::string> output(false, "");
	try {
		// Check for empty path
		if (filePath.empty()) {
			output.second = "File path is empty.";
			return output;
		}

		// Check existence and type
		if (!std::filesystem::exists(filePath)) {
			output.second = "File does not exist.";
			return output;
		}
		if (!std::filesystem::is_regular_file(filePath)) {
			output.second = "Path exists but is not a regular file.";
			return output;
		}

		// Attempt removal
		output.first = std::filesystem::remove(filePath);
		if (!output.first) {
			output.second = "File could not be removed (unknown reason).";
		}
	}
	catch (const std::filesystem::filesystem_error& e) {
		output.second = std::string("Filesystem error: ") + e.what();
	}
	catch (const std::exception& e) {
		output.second = std::string("Exception: ") + e.what();
	}
	catch (...) {
		output.second = "Unknown error during file removal.";
	}

	return output;
}

/**
 * @brief Copy a regular file with a CopyBehavior policy; see copyFile() in FileHandler.h.
 * @details Branches on whether the destination exists. Filesystem errors are caught and their text returned. The
 *          RenameExisting branch renames the old destination with std::rename() before copying.
 * @par Algorithm
 *      1. If the destination does not exist: copy with copy_options::none.
 *      2. FailIfExists: return (false, "Destination file exists.").
 *      3. OverwriteIfExists: copy with overwrite_existing.
 *      4. RenameExisting: rename the destination to the first free suffixed name; then copy to the original path.
 *      5. RenameNew: copy to the first free suffixed name (the name is not returned to the caller).
 * @param sourcePath Source file.
 * @param destPath   Destination file.
 * @param behavior   Policy when the destination exists.
 * @return (success, message).
 */
std::pair<bool, std::string> FileHandler::copyFile(const std::string& sourcePath, const std::string& destPath, CopyBehavior behavior)
{
	std::pair<bool, std::string> output(false, "");
	namespace fs = std::filesystem;
	fs::path dst(destPath);

	// Helper to generate a new file name with _ddd suffix
	auto generateSuffixedName = [](const fs::path& basePath) -> fs::path {
		fs::path dir = basePath.parent_path();
		std::string stem = basePath.stem().string();
		std::string ext = basePath.extension().string();
		int counter = 1;
		fs::path candidate;
		do {
			char suffix[16];
			std::snprintf(suffix, sizeof(suffix), "_%03d", counter++);
			candidate = dir / (stem + suffix + ext);
		} while (fs::exists(candidate));
		return candidate;
		};

	try {
		if (fs::exists(dst)) {
			switch (behavior) {
			case CopyBehavior::FailIfExists:
				output.first = false;
				output.second = "Destination file exists.";
				return output;
			case CopyBehavior::OverwriteIfExists:
				output.first = fs::copy_file(sourcePath, destPath, fs::copy_options::overwrite_existing);
				return output;
			case CopyBehavior::RenameExisting: {
				fs::path newName = generateSuffixedName(dst);
				if (std::rename(destPath.c_str(), newName.string().c_str()) != 0) {
					output.first = false;
					output.second = "Failed to rename existing file.";
					return output;
				}
				output.first = fs::copy_file(sourcePath, destPath, fs::copy_options::none);
				return output;
			}
			case CopyBehavior::RenameNew: {
				fs::path newName = generateSuffixedName(dst);
				output.first = fs::copy_file(sourcePath, newName.string(), fs::copy_options::none);
				return output;
			}
			}
		}
		else {
			output.first = fs::copy_file(sourcePath, destPath, fs::copy_options::none);
			return output;
		}
	}
	catch (const fs::filesystem_error& e) {
		output.second = e.what();
	}
	return output;
}

/**
 * @brief Move (rename) a regular file with a WriteBehavior policy; see moveFile() in FileHandler.h.
 * @details The source must exist and be a regular file, and an existing destination must also be a regular file. The
 *          policy then decides what happens to the destination. Filesystem errors are caught and their text returned.
 * @par Algorithm
 *      1. Reject a missing or non-regular source, and a destination that exists but is not a regular file.
 *      2. Overwrite: remove the destination (the result of remove() is not checked).
 *      3. RenameExisting: rename the destination to a free suffixed name with std::rename().
 *      4. RenameNew: rename the source to a free suffixed name and return success at once.
 *      5. Skip: return (false, "...skipped").
 *      6. Rename the source to the destination with std::filesystem::rename().
 * @param sourcePath Source file.
 * @param destPath   Destination path.
 * @param behavior   Policy when the destination exists.
 * @return (success, message).
 */
std::pair<bool, std::string> FileHandler::moveFile(const std::string& sourcePath, const std::string& destPath, WriteBehavior behavior)
{
	using namespace std::filesystem;

	// Helper to generate a new file name with _ddd suffix
	auto generateSuffixedName = [](const path& basePath) -> path {
		path dir = basePath.parent_path();
		std::string stem = basePath.stem().string();
		std::string ext = basePath.extension().string();
		int counter = 1;
		path candidate;
		do {
			char suffix[16];
			std::snprintf(suffix, sizeof(suffix), "_%03d", counter++);
			candidate = dir / (stem + suffix + ext);
		} while (exists(candidate));
		return candidate;
		};

	try {
		if (!FileHandler::exists(sourcePath) || !FileHandler::isFile(sourcePath)) {
			return { false, "Source file does not exist or is not a regular file." };
		}
		if (FileHandler::exists(destPath)) {
			if (!FileHandler::isFile(destPath)) {
				return { false, "Destination path exists and is not a regular file." };
			}
			switch (behavior) {
			case WriteBehavior::Overwrite:
				std::filesystem::remove(destPath);
				break;
			case WriteBehavior::RenameExisting: {
				std::filesystem::path newName = generateSuffixedName(destPath);
				if (std::rename(destPath.c_str(), newName.string().c_str()) != 0) {
					return { false, "Failed to rename existing destination file." };
				}
				break;
			}
			case WriteBehavior::RenameNew: {
				std::filesystem::path newName = generateSuffixedName(destPath);
				if (std::rename(sourcePath.c_str(), newName.string().c_str()) != 0) {
					return { false, "Failed to rename new file to avoid overwrite." };
				}
				return { true, "" };
			}
			case WriteBehavior::Skip:
				return { false, "Destination file exists. Operation skipped." };
			}
		}
		std::filesystem::rename(sourcePath, destPath);
		return { true, "" };

	}
	catch (const std::filesystem::filesystem_error& e) {
		return { false, e.what() };
	}
}

/**
 * @brief Text overload of getFileSize(); delegates with the regular-file check on.
 * @param filePath Path as text.
 * @return The size, or the unsigned maximum on failure.
 */
unsigned long long FileHandler::getFileSize(const std::string& filePath)
{
	return getFileSize(std::filesystem::path(filePath));
}

/**
 * @brief Path overload of getFileSize(); delegates with the regular-file check on.
 * @param filePath Path to the file.
 * @return The size, or the unsigned maximum on failure.
 */
unsigned long long FileHandler::getFileSize(const std::filesystem::path& filePath)
{
	return getFileSize(filePath, true);
}

/**
 * @brief Size of an entry with an optional regular-file check; see the header for the algorithm and warnings.
 * @param filePath Path to the entry.
 * @param check    Require a regular file.
 * @return The size, or the unsigned maximum on failure.
 */
unsigned long long FileHandler::getFileSize(const std::filesystem::path& filePath, bool check)
{
	if (!FileHandler::exists(filePath) || (check && !FileHandler::isFile(filePath)))
		return -1L;
	try {
		return static_cast<unsigned long long>(std::filesystem::file_size(filePath));
	}
	catch (const std::filesystem::filesystem_error&) {
            return -1L;
	}
}

/**
 * @brief Current working directory; see getCurrentPath() in FileHandler.h.
 * @details Calls std::filesystem::current_path() without an error code, so a failure throws.
 * @return The working directory.
 */
std::filesystem::path FileHandler::getCurrentPath()
{
	return std::filesystem::current_path();
}

/**
 * @brief First entry named @p childName below @p parent; see findChild() in FileHandler.h.
 * @details Iterates with range-for, once recursively or once at the top level, and returns on the first name match.
 *          Errors (including a failing increment) are caught and the empty path is returned.
 * @param parent    Folder to search.
 * @param childName File name to match.
 * @param recursive Search subfolders too.
 * @return The match, or an empty path.
 */
std::filesystem::path FileHandler::findChild(const std::filesystem::path& parent, const std::string& childName, bool recursive)
{
	std::filesystem::path empty{ "" };
	try {
		if (recursive) {
			for (const auto& entry : std::filesystem::recursive_directory_iterator(parent)) {
				if (entry.path().filename() == childName) {
					return entry.path();
				}
			}
		}
		else {
			for (const auto& entry : std::filesystem::directory_iterator(parent)) {
				if (entry.path().filename() == childName) {
					return entry.path();
				}
			}
		}
	}
	catch (const std::filesystem::filesystem_error&) {
		// Ignore errors
	}

	return empty;
}
