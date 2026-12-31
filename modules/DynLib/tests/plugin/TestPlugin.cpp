/**
 * @file TestPlugin.cpp
 * @brief Minimal shared library used by the TK4CPP::DynLib tests.
 * @details Exports one function, `tk4cpp_dynlib_test_add`, that adds two integers, and one
 *          function that is only used to check the Binding policy on POSIX systems.
 */

#if defined(_WIN32)
#define TK4CPP_DYNLIB_TEST_API extern "C" __declspec(dllexport)
#else
#define TK4CPP_DYNLIB_TEST_API extern "C" __attribute__((visibility("default")))
#endif

/**
 * @brief Adds two integers. Used to check that the resolved symbol is callable.
 * @param a First operand.
 * @param b Second operand.
 * @return `a + b`.
 */
TK4CPP_DYNLIB_TEST_API int tk4cpp_dynlib_test_add(int a, int b) {
    return a + b;
}
