set(_sources
    src/FileHandler.cpp
    src/FileStat.cpp
    src/FolderHandler.cpp
    src/SizeFormat.cpp
    src/TimeParse.cpp
    src/System.cpp
    src/UUIDHandler.cpp
    src/Value.cpp
    src/Version.cpp
)

set(_module_deps Thread)
set(_exclude_headers)

# Optional Crypto support. When TK4CPP::Crypto is part of the build, the UUID generators draw their random octets
# from TK4CPP::Crypto::randomBytes() (OpenSSL RAND_bytes) instead of std::random_device. Crypto is then a
# dependency of Utility (listed in MODULE_DEPENDS, so the installed package loads it), and OpenSSL 3.0 is needed.
# Without Crypto, Utility keeps its previous behaviour and has no OpenSSL dependency.
if(TK4CPP_BUILD_CRYPTO)
    list(APPEND _module_deps Crypto)
endif()

#find_package(Thread REQUIRED)

tk4cpp_add_module(
    NAME            Utility
    DESCRIPTION     "General purpose utilities: values, properties, files, versions, UUIDs, system info"
    SOURCES         ${_sources}
    MODULE_DEPENDS  ${_module_deps}
    #PRIVATE_LINK    Thread
    #PRIVATE_PACKAGES Thread
    EXCLUDE_HEADERS ${_exclude_headers}
)

if(TK4CPP_BUILD_CRYPTO)
    foreach(_util_target IN ITEMS TK4CPP_Utility TK4CPP_Utility_static)
        if(TARGET ${_util_target})
            target_compile_definitions(${_util_target} PRIVATE TK4CPP_UTILITY_WITH_CRYPTO=1)
        endif()
    endforeach()
endif()
