/**
 * @file Export.h
 * @brief Symbol visibility macro of the TK4CPP::ThreadPool library.
 * @details
 * Only one macro is provided, TK4CPP_TP_API. It expands to the platform's symbol export or import
 * attribute when the library is built or consumed as a shared library, and to nothing for static builds.
 *
 * The selection is made by two compile definitions set by the CMake target:
 * - TK4CPP_TP_SHARED: the library is shared. Defined PUBLIC, so it is seen by consumers too.
 * - TK4CPP_TP_BUILDING: the library itself is being compiled. Defined PRIVATE.
 *
 * Symbols are hidden by default on GCC and Clang (the module compiles with hidden visibility), so every
 * exported class must carry TK4CPP_TP_API. The Windows branch (dllexport/dllimport) has not been verified
 * on Windows.
 */
#pragma once

/**
 * @def TK4CPP_TP_API
 * @brief Expands to the export or import attribute of the ThreadPool library, or to nothing.
 * @details
 * Expansion table:
 * | Configuration | Windows | GCC / Clang | Other |
 * |---|---|---|---|
 * | Static (TK4CPP_TP_SHARED not defined) | empty | empty | empty |
 * | Shared, building (TK4CPP_TP_BUILDING defined) | `__declspec(dllexport)` | `visibility("default")` | empty |
 * | Shared, consuming | `__declspec(dllimport)` | `visibility("default")` | empty |
 *
 * @warning The Windows path is not verified. Other compilers than GCC and Clang fall through to an empty macro.
 */
#if defined(TK4CPP_TP_SHARED)
#  if defined(_WIN32)
#    if defined(TK4CPP_TP_BUILDING)
#      define TK4CPP_TP_API __declspec(dllexport)
#    else
#      define TK4CPP_TP_API __declspec(dllimport)
#    endif
#  elif defined(__GNUC__) || defined(__clang__)
#    define TK4CPP_TP_API __attribute__((visibility("default")))
#  else
#    define TK4CPP_TP_API
#  endif
#else
#  define TK4CPP_TP_API
#endif
