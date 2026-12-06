/**
 * @file FileHandler.h
 * @brief Static helpers for file names, file contents, copying, moving, removing and sizes.
 * @details Companion of FolderHandler (folder operations) and of FileArtifact in Value.hpp. The functions are static
 *          and stateless. Most take std::string or std::filesystem::path; some report failure through a
 *          std::pair<bool, std::string>, others through a sentinel value (an empty string, an empty vector, a
 *          null pointer or -1).
 * @since 0.1.0
 */
#pragma once
#include <string>
#include "TK4CPP/Utility/Export.h"
#include <vector>
#include <iostream>
#include <sstream>
#include <fstream>
#include <filesystem>

namespace TK4CPP
{
	namespace Utility
	{
		// FILEHANDLER.H

		 /**
		  * @brief Provides static utility methods for file management.
		  * @details
		  * The FileHandler class offers a comprehensive set of static methods for file operations,
		  * including existence checks, type queries, reading and writing file contents, listing files,
		  * removing, copying and moving files, and obtaining file sizes.
		  * Folder management (creation, removal, listing of subfolders, type checks) lives in FolderHandler.
		  *
		  * @warning Each method documents its own error behaviour. A method that returns a plain value cannot report
		  *          why it failed, so the cause is lost (for example readStringFromFile() returns "" for both an empty file
		  *          and a failed read).
		  * @todo The m_B...m_EB and m_*Str members are plain const and const char* members. Converting the integers to
		  *       static constexpr would make them implicitly inline (C++17) and remove the need for out-of-class definitions
		  *       when they are bound to references. Not done here because it changes the header's code lines.
		  * It supports both std::string and std::filesystem::path for path arguments where appropriate.
		  *
		  * Key features:
		  * - Existence and type checks for files.
		  * - Reading and writing file contents as strings.
		  * - Listing the files of a directory.
		  * - Removing files.
		  * - Copying files with configurable behavior if the destination exists.
		  * - Moving (renaming) files.
		  * - Getting file sizes.
		  *
		  * Methods are static. Not every method catches exceptions: removeFile(), copyFile(), moveFile(), listFiles(),
		  * findChild() and writeStringToFile() handle filesystem errors as described on each method, while exists(),
		  * isFile() (path overload), getCurrentPath(), concatNames() and the path overloads of getFileSize() can propagate
		  * std::filesystem::filesystem_error. See the warnings on those methods.
		  * Every operation is implemented with std::filesystem and iostreams; the implementation does not call stat, DIR or dirent directly.
		  *
		  * @since 0.1.0.0
		  */
		class TK4CPP_UTILITY_EXPORT FileHandler
		{
		public:


			/**
			 * @brief Name and size of one file, as stored in a FolderInfo.
			 * @details The size is not initialised by default; set it before use.
			 */
			struct FileInfo {
				/// File name (no directory part).
				std::string name;
				/// File size in bytes. Not initialised by default.
				uintmax_t size;
			};

			/**
			 * @brief A folder path with its total size and the files directly inside it.
			 * @details Plain data: no function in this class fills it. totalSize is 0 by default.
			 */
			struct FolderInfo {
				/// Folder path as text.
				std::string path;
				/// Sum of the sizes of the files in #files, in bytes.
				uintmax_t totalSize = 0;
				/// Files directly inside the folder (not recursive).
				std::vector<FileInfo> files;
			};


		public:

			/// @name Byte multipliers (powers of 1024)
			/// Values for 1, 2^10, 2^20, ..., 2^60 bytes. They are plain const integers (not constexpr), so binding one to a
			/// reference needs an out-of-class definition; see the @todo on FileHandler.
			/// @{
			/// One byte.
			static const unsigned long long m_B  = 1ULL;
			/// 2^10 bytes.
			static const unsigned long long m_KB = 1024ULL;
			/// 2^20 bytes.
			static const unsigned long long m_MB = 1024ULL * 1024ULL;
			/// 2^30 bytes.
			static const unsigned long long m_GB = 1024ULL * 1024ULL * 1024ULL;
			/// 2^40 bytes.
			static const unsigned long long m_TB = 1024ULL * 1024ULL * 1024ULL * 1024ULL;
			/// 2^50 bytes.
			static const unsigned long long m_PB = 1024ULL * 1024ULL * 1024ULL * 1024ULL* 1024ULL;
			/// 2^60 bytes.
			static const unsigned long long m_EB = 1024ULL * 1024ULL * 1024ULL * 1024ULL* 1024ULL* 1024ULL;
			/// @}

			/// @name Unit labels used by sizeToString()
			/// @{
			/// Label for plain bytes; note the word form "Byte", not "B".
			static constexpr const char* m_BStr ="Byte";
			/// Label for 2^10 bytes.
			static constexpr const char* m_KBStr="KB";
			/// Label for 2^20 bytes.
			static constexpr const char* m_MBStr="MB";
			/// Label for 2^30 bytes.
			static constexpr const char* m_GBStr="GB";
			/// Label for 2^40 bytes.
			static constexpr const char* m_TBStr="TB";
			/// Label for 2^50 bytes.
			static constexpr const char* m_PBStr="PB";
			/// Label for 2^60 bytes.
			static constexpr const char* m_EBStr="EB";
			/// @}

		public:

			/**
			 * @brief Checks if a file or directory exists at the given path.
			 * @param path Path to check.
			 * @return true if the file or directory exists, false otherwise.
			 * @since 0.1.0.0

			 */
			/**
			 * @brief Existence test for a path given as text.
			 * @details Converts the text to a path and forwards to exists(const std::filesystem::path&).
			 * @param path Path to check.
			 * @return True if the path exists. Follows symbolic links.
			 * @throws std::filesystem::filesystem_error if the existence test fails (no error code is used).
			 */
			static bool exists(const std::string& path);

			/**
			 * @brief Checks if a file or directory exists at the given filesystem path.
			 * @param path std::filesystem::path object to check.
			 * @return true if the file or directory exists, false otherwise.
			 * @since 0.1.0.0
			 */
			/**
			 * @brief Existence test for a std::filesystem::path.
			 * @details Calls std::filesystem::exists() without an error code, so a failure throws instead of returning false.
			 * @param path Path to check.
			 * @return True if the path exists. Follows symbolic links; a dangling link does not exist.
			 * @throws std::filesystem::filesystem_error on a permission or I/O error during the test.
			 */
			static bool exists(const std::filesystem::path& path);

			/**
			 * @brief Determines if the given path is a regular file.
			 * @param path Path to check.
			 * @return true if the path is a file, false otherwise.
			 * @since 0.1.0.0
			 */
			static bool isFile(const std::string& path);

			/**
			 * @brief Regular-file test for a std::filesystem::path.
			 * @details Uses std::filesystem::is_regular_file() without an error code. Symbolic links are followed.
			 * @param path Path to test.
			 * @return True if the path is, or links to, a regular file.
			 * @throws std::filesystem::filesystem_error on a permission or I/O error (unlike the std::string overload).
			 */
			static bool isFile(const std::filesystem::path& path);
			
			/**
			 * @brief Join two path fragments with the separator of the platform.
			 * @details Equivalent to parent / child. If child is absolute, the result is child (standard operator/ rule).
			 * @param parent Leading part.
			 * @param child  Trailing part.
			 * @return The joined path.
			 * @note The result is not normalised: "a/" / "b" gives "a/b" and "a" / "" gives "a/".
			 */
			static std::filesystem::path concatNames(const std::filesystem::path& parent, const std::filesystem::path& child);

			/**
			 * @brief Gets the absolute path of the given file or directory.
			 * @param path Relative or absolute path.
			 * @return Absolute path as a string. If an error occurs, returns the input path.
			 * @since 0.1.0.0
			 */
			static std::string getFullName(const std::string& path);

			/**
			 * @brief Last component of a path, or an empty string.
			 * @param path Path to examine.
			 * @return path.filename() as text; empty for "/" or for a path ending in a separator.
			 */
			static std::string getFileName(const std::filesystem::path& path);

			/**
			 * @brief Text overload of getFileName().
			 * @param path Path as text.
			 * @return The file name part, or an empty string.
			 */
			static std::string getFileName(const std::string& path);

			/**
			 * @brief Extension of the file name, including the leading dot.
			 * @details Uses std::filesystem::path::extension(): only the last dot counts, so "a.tar.gz" gives ".gz" and
			 *          ".profile" gives an empty result (the dot-file has no extension).
			 * @param path Path to examine.
			 * @return The extension, or an empty string.
			 */
			static std::string getExtension(const std::filesystem::path& path);

			/**
			 * @brief Text overload of getExtension().
			 * @param path Path as text.
			 * @return The extension including the dot, or an empty string.
			 */
			static std::string getExtension(const std::string& path);

			/**
			 * @brief Human readable size using binary units, e.g. "1.5 KB" or "1 Byte".
			 * @details The largest unit whose divisor does not exceed the size is chosen (EB, PB, TB, GB, MB, KB, otherwise
			 *          bytes), and the value is size / divisor, printed with the default stream precision of six significant
			 *          digits. The labels are m_*Str. Plain bytes use the word "Byte", and no plural form is used.
			 * @par Algorithm
			 *      1. Test size against the divisors in descending order (EB .. KB).
			 *      2. For the first divisor d with size >= d, print \f$ size / d \f$ followed by a space and the label.
			 *      3. If none matches, print size followed by " Byte".
			 * @par Example
			 *      @code
			 *      sizeToString(1536);            // "1.5 KB"
			 *      sizeToString(1ull << 60);      // "1 EB"
			 *      sizeToString(~0ull);           // "16 EB" (six significant digits)
			 *      @endcode
			 * @param size Size in bytes.
			 * @return The formatted text. The decimal separator follows the global C++ locale of the stream, so a process
			 *         that calls std::locale::global() with a comma-decimal locale gets "1,5 KB".
			 * @note Unlike formatSize() in SizeFormat.hpp, this method uses the stream's locale and six significant digits.
			 */
			static std::string sizeToString(unsigned long long size);

			/**
			 * @brief Specifies behavior when the destination file already exists.
			 * @since 0.1.0.0
			 */
			enum class WriteBehavior {
				Overwrite,         ///< Overwrite the existing file.
				RenameExisting,    ///< Rename the existing file with a _ddd suffix before the extension.
				RenameNew,         ///< Rename the new file with a _ddd suffix before the extension.
				Skip               ///< Do not write the file if it exists.
			};

			/**
			 * @brief Writes a string to a file, with configurable behavior if the file exists.
			 *
			 * This method writes the specified string @p content to the file at @p path.
			 * If the file already exists, the action taken depends on the @p behavior parameter:
			 * - WriteBehavior::Overwrite: Overwrites the existing file with the new content.
			 * - WriteBehavior::RenameExisting: Renames the existing file by appending a numeric suffix (e.g., _001, _002) before the extension, then writes the new content to the original path.
			 * - WriteBehavior::RenameNew: Writes the new content to a new file with a numeric suffix before the extension, leaving the existing file unchanged.
			 * - WriteBehavior::Skip: Skips writing and returns an empty string.
			 *
			 * The function returns the name of the file containing the written data, which may differ from @p path if renaming occurred.
			 * If the operation fails or is skipped, an empty string is returned.
			 *
			 * @param path Path of the file to write (as a string).
			 * @param content String content to write to the file.
			 * @param behavior Behavior to apply if the file already exists (default: WriteBehavior::Overwrite).
			 * @return Name of the file containing the data, or empty string on failure or if skipped.
			 * @throws std::filesystem::filesystem_error from the existence checks of the suffixed-name search. I/O errors are not
			 *         thrown: robustWrite() catches them, so the function returns an empty path instead.
			 * @note This overload converts the string path to std::filesystem::path and delegates to the corresponding method.
			 * @see writeStringToFile(const std::filesystem::path&, const std::string&, WriteBehavior)
			 * @since 0.1.0.0
			 */
			static std::filesystem::path writeStringToFile(const std::string& path, const std::string& content, WriteBehavior behavior = WriteBehavior::Overwrite);

			/**
			 * @brief Writes a string to a file, with configurable behavior if the file exists (filesystem path version).
			 *
			 * This method writes the specified string @p content to the file at @p path.
			 * If the file already exists, the action taken depends on the @p behavior parameter:
			 * - WriteBehavior::Overwrite: Overwrites the existing file with the new content.
			 * - WriteBehavior::RenameExisting: Renames the existing file by appending a numeric suffix (e.g., _001, _002) before the extension, then writes the new content to the original path.
			 * - WriteBehavior::RenameNew: Writes the new content to a new file with a numeric suffix before the extension, leaving the existing file unchanged.
			 * - WriteBehavior::Skip: Skips writing and returns an empty string.
			 *
			 * The function returns the name of the file containing the written data, which may differ from @p path if renaming occurred.
			 * If the operation fails or is skipped, an empty string is returned.
			 *
			 * @param path Path of the file to write (as std::filesystem::path).
			 * @param content String content to write to the file.
			 * @param behavior Behavior to apply if the file already exists (default: WriteBehavior::Overwrite).
			 * @return Name of the file containing the data, or empty string on failure or if skipped.
			 * @throws std::filesystem::filesystem_error from the existence checks of the suffixed-name search. I/O errors are not
			 *         thrown: robustWrite() catches them, so the function returns an empty path instead.
			 * @see writeStringToFile(const std::string&, const std::string&, WriteBehavior)
			 * @since 0.1.0.0
			 */
			static std::filesystem::path writeStringToFile(const std::filesystem::path& path, const std::string& content, WriteBehavior behavior = WriteBehavior::Overwrite);

			/**
				 * @brief Writes the provided string content to the given output file stream.
				 * @details
				 * This operation writes the entire @p content to the output file stream @p ofs.
				 * It robustly handles all exceptions that may be thrown during the write operation,
				 * including but not limited to:
				 * - std::ios_base::failure: Thrown if a stream error occurs (e.g., disk full, permission denied, file not open).
				 * - std::bad_alloc: Thrown if memory allocation fails during the operation.
				 * - Any other standard or implementation-defined exceptions.
				 *
				 * The function sets the exception mask on the stream to ensure exceptions are thrown
				 * for failbit and badbit conditions, and catches all exceptions, providing detailed error reporting.
				 *
				 * @param ofs Reference to an open std::ofstream.
				 * @param content String content to write.
				 * @return true if the write succeeds, false otherwise.
				 * @note The stream must be open and ready for writing.
				 * @note Side effects: the exception mask of @p ofs is set to failbit|badbit and stays set after the call. The
				 *       error text is written to std::cerr. Success means the characters were accepted by the stream buffer,
				 *       not that they reached the disk: a flush or close error is not detected here.
				 * @since 0.1.0.0
				 */
			static bool robustWrite(std::ofstream& ofs, const std::string& content);

			/**
			 * @brief Reads the entire content of a file into a string.
			 * @param path Path of the file to read.
			 * @return String containing the file content. Returns empty string if file cannot be read.
			 * @warning An empty result is ambiguous: it is returned both for an empty file and for a file that cannot be
			 *          opened. Use FileHandler::exists() or readByteFromFile() if the difference matters.
			 * @since 0.1.0.0
			 */
			static std::string readStringFromFile(const std::string& path);
			/**
			 * @brief Read a whole file into a byte vector.
			 * @details The file is opened in binary mode, its size is taken from the end position, and the content is read in
			 *          one call. The result distinguishes a read failure from an empty file.
			 * @par Algorithm
			 *      1. An empty path returns nullptr.
			 *      2. Open the file with the position at the end; failure returns nullptr.
			 *      3. Take the end position as the size; a negative position returns nullptr.
			 *      4. Seek to the start, allocate the vector, and return it at once if the size is zero.
			 *      5. Read the bytes; a short read returns nullptr.
			 * @par Complexity
			 *      O(n) in the size of the file, with one allocation.
			 * @param path File to read.
			 * @return The bytes, an empty vector for an empty file, or nullptr when the file cannot be opened or read.
			 * @warning The size is taken from tellg(), so for a file that is not seekable (for example a FIFO) the call
			 *          returns nullptr or throws std::bad_alloc from the allocation.
			 */
			static std::shared_ptr<std::vector<std::byte>> readByteFromFile(const std::string& path);

			/**
			 * @brief Lists all regular files in the specified directory (non-recursive, cross-platform, robust).
			 *
			 * This method lists all regular files (not folders or special entries) in the directory at @p folderPath.
			 * - Uses std::filesystem for cross-platform compatibility and exception safety.
			 * - Returns only file names (not full paths), excluding folders and special entries.
			 * - If @p folderPath does not exist, is not a directory, or is inaccessible, returns an empty vector.
			 * - Handles both relative and absolute paths.
			 * - Catches and ignores all filesystem exceptions.
			 *
			 * @param folderPath Path to the directory (relative or absolute).
			 * @return Vector of file names (not including folders or special entries).
			 * @note Uses std::filesystem::directory_iterator and is_regular_file.
			 * @since 0.1.0.0
			 */
			static std::vector<std::string> listFiles(const std::string& folderPath);

			/**  @brief Removes a file by path string.
			@details
			Validates the input path, checks existence and type, and attempts removal.
			Returns a pair: success flag and error message (if any).
			@param filePath File path as std::string.
			@return std::pair<bool, std::string> (success, error message).
			@since 0.1.0
			*/
			static std::pair<bool, std::string> removeFile(const std::string& filePath);

			/**
			 * @brief Removes a file by std::filesystem::path.
			 * @details
			 * Checks for empty path, existence, and file type. Attempts removal and handles all exceptions.
			 * Returns a pair: success flag and error message (if any).
			 * @param filePath File path as std::filesystem::path.
			 * @return std::pair<bool, std::string> (success, error message).
			 * @since 0.1.0
			 * @see std::filesystem::remove
			 * @see FileHandler::removeFile(const std::string&)
			 */
			static std::pair<bool, std::string> removeFile(const std::filesystem::path& filePath);

			/**
			 * @brief Specifies behavior when destination file already exists.
			 * @details
			 * - FailIfExists: Do not overwrite existing file (default).
			 * - OverwriteIfExists: Overwrite existing file.
			 * - RenameExisting: Rename the existing file before copying.
			 * - RenameNew: Rename the new file to avoid overwriting the existing file.
			 * @since 0.1.0.0
			 */
			enum class CopyBehavior {
				FailIfExists,         ///< Do not overwrite existing file (default).
				OverwriteIfExists,    ///< Overwrite existing file.
				RenameExisting,       ///< Rename the existing file before copying.
				RenameNew             ///< Rename the new file to avoid overwriting the existing file.
			};

			/**
			 * @brief Copies a file to a new location with configurable behavior if the destination file exists.
			 *
			 * This method attempts to copy the file specified by @p sourcePath to @p destPath.
			 * The behavior when the destination file already exists is controlled by the @p behavior parameter:
			 * - @ref CopyBehavior::FailIfExists "FailIfExists": The copy operation fails if the destination file exists (default).
			 * - @ref CopyBehavior::OverwriteIfExists "OverwriteIfExists": The destination file is overwritten if it exists.
			 * - @ref CopyBehavior::RenameExisting "RenameExisting": The existing destination file is renamed by appending a suffix (_001, _002, ...) before the extension, then the copy proceeds to the original destination path.
			 * - @ref CopyBehavior::RenameNew "RenameNew": The new file is copied with a suffix (_001, _002, ...) before the extension, leaving the existing file unchanged.
			 *
			 * The method returns a pair:
			 * - first: true if the copy succeeded, false otherwise.
			 * - second: an error message if the copy failed, or an empty string on success.
			 *
			 * If renaming occurs, the suffix (_ddd) is added before the file extension, where ddd is a three-digit incremental number (e.g., file_001.txt).
			 *
			 * @param sourcePath Path to the source file to copy.
			 * @param destPath Path to the destination file.
			 * @param behavior Behavior if the destination file exists (default: @ref CopyBehavior::FailIfExists "FailIfExists").
			 * @return std::pair<bool, std::string> where first is the success flag and second is the error message.
			 * @note Uses std::filesystem::copy_file. Only std::filesystem::filesystem_error is caught. The RenameNew behaviour
			 *       returns no name for the new copy, so the caller cannot find it. RenameExisting renames the old destination
			 *       before copying: if the copy then fails, the old file stays under its suffixed name.
			 * @since 0.1.0.0
			 */

			static std::pair<bool, std::string> copyFile(const std::string& sourcePath, const std::string& destPath, CopyBehavior behavior = CopyBehavior::FailIfExists);

			/**
			 * @brief Moves (renames) a file, with configurable behavior if the destination file exists.
			 *
			 * This method moves (renames) the file at @p sourcePath to @p destPath.
			 * The behavior when the destination file already exists is controlled by @p behavior:
			 * - @ref WriteBehavior::Overwrite "Overwrite": Overwrites the existing destination file.
			 * - @ref WriteBehavior::RenameExisting "RenameExisting": Renames the existing destination file by appending a suffix (_001, _002, ...) before the extension, then moves the source file to the original destination path.
			 * - @ref WriteBehavior::RenameNew "RenameNew": Renames the new file by appending a suffix (_001, _002, ...) before the extension, leaving the existing file unchanged.
			 * - @ref WriteBehavior::Skip "Skip": Does not move the file and returns an error message.
			 *
			 * The method returns a pair:
			 * - first: true if the move succeeded, false otherwise.
			 * - second: an error message if the move failed, or an empty string on success.
			 *
			 * @param sourcePath Source file path.
			 * @param destPath Destination file path.
			 * @param behavior Behavior if the destination file exists (default: @ref WriteBehavior::Overwrite "Overwrite").
			 * @return std::pair<bool, std::string> where first is the success flag and second is the error message.
			 * @since 0.1.0.0
			 */
			static std::pair<bool, std::string> moveFile(const std::string& sourcePath, const std::string& destPath, WriteBehavior behavior = WriteBehavior::Overwrite);

			/**
			 * @brief Gets the size of a file in bytes.
			 *
			 * This method returns the size of the file at @p filePath in bytes.
			 * Uses std::filesystem for improved reliability and cross-platform support.
			 * If the file does not exist or is not a regular file, returns -1, which is the unsigned maximum
			 * std::numeric_limits<unsigned long long>::max(). Errors from the existence check are not caught (see the warning
			 * on getFileSize(const std::filesystem::path&, bool)).
			 *
			 * @param filePath Path to the file.
			 * @return File size in bytes, or -1 if not accessible or not a regular file.
			 * @since 0.1.0.0
			 */
			static unsigned long long getFileSize(const std::string& filePath);

			/**
			 * @brief Size of a regular file, path overload.
			 * @details Equivalent to getFileSize(filePath, true).
			 * @param filePath Path to the file.
			 * @return The size in bytes, or the unsigned maximum (see getFileSize(const std::string&)) on failure.
			 * @see getFileSize(const std::filesystem::path&, bool)
			 */
			static unsigned long long getFileSize(const std::filesystem::path& filePath);

			/**
			 * @brief Size of an entry, with an optional regular-file check.
			 * @details Returns the unsigned maximum if the path does not exist or, when @p check is set, is not a regular file.
			 *          With @p check false, the call still fails for entries whose size std::filesystem::file_size() cannot
			 *          report (such as directories).
			 * @par Algorithm
			 *      1. If the existence test fails, or check is set and isFile() fails, return the unsigned maximum.
			 *      2. Otherwise return std::filesystem::file_size(); a failure of that call returns the unsigned maximum.
			 * @param filePath Path to the entry.
			 * @param check    Require a regular file.
			 * @return The size in bytes, or std::numeric_limits<unsigned long long>::max() (the value of -1) on failure.
			 * @warning The existence test is outside the try block, so the non-throwing std::filesystem::exists() can propagate
			 *          std::filesystem::filesystem_error (for example on a permission error). The file_size() call is guarded.
			 */
			static unsigned long long getFileSize(const std::filesystem::path& filePath, bool check);

			/**
			 * @brief Gets the current working directory as a std::filesystem::path.
			 *
			 * This static method returns the absolute path of the process's current working directory.
			 * It uses std::filesystem::current_path() to obtain the value, which reflects the directory
			 * from which the application was launched or the last directory set via std::filesystem::current_path().
			 *
			 * @return The current working directory as a std::filesystem::path object.
			 *
			 * @see https://en.cppreference.com/w/cpp/filesystem/current_path
			 * @see https://en.cppreference.com/w/cpp/filesystem/path
			 * @since 0.1.0.0
			 *
			 * @par Example
			 * @code
			 * auto cwd = TK4CPP::Utility::FileHandler::getCurrentPath();
			 * std::cout << "Current directory: " << cwd << std::endl;
			 * @endcode
			 */
			static std::filesystem::path getCurrentPath();

			/**
			 * @brief Find the first entry with a given file name below a folder.
			 * @details Iterates the folder (recursively when requested) in directory order and returns the first path whose
			 *          file name equals childName. Symbolic links are not followed by the recursive iteration.
			 * @param parent    Folder to search.
			 * @param childName File name to look for (not a path).
			 * @param recursive Search the subfolders too.
			 * @return The path found, or an empty path if there is none or the folder cannot be read.
			 * @note Errors are swallowed; an unreadable folder is the same as an empty one.
			 */
			static std::filesystem::path findChild(const std::filesystem::path& parent, const std::string& childName, bool recursive);
		};
	}

}