# DynLib module: runtime loading of shared libraries (dlopen family on POSIX, LoadLibraryW on Windows).
# No third-party dependency. ${CMAKE_DL_LIBS} provides dlopen/dlsym on glibc older than 2.34 and is empty elsewhere.

tk4cpp_add_module(
    NAME             DynLib
    DESCRIPTION      "Runtime loading of shared libraries: open with a Binding policy, look up symbols as std::expected results, unload on destruction"
    SOURCES          src/DynLib.cpp
    PRIVATE_LINK     ${CMAKE_DL_LIBS}
)
