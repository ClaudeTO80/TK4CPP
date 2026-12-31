# One GoogleTest executable: TK4CPP_DynLib_tests. It loads a small test plugin built next to it as a
# MODULE library, so the tests need no fixture file on disk.
add_library(TK4CPP_DynLib_testplugin MODULE plugin/TestPlugin.cpp)
set_target_properties(TK4CPP_DynLib_testplugin PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

tk4cpp_add_tests(
    MODULE DynLib
    SOURCES DynLibTest.cpp
)

add_dependencies(TK4CPP_DynLib_tests TK4CPP_DynLib_testplugin)
target_compile_definitions(TK4CPP_DynLib_tests PRIVATE
    TK4CPP_DYNLIB_TEST_PLUGIN="$<TARGET_FILE:TK4CPP_DynLib_testplugin>")
