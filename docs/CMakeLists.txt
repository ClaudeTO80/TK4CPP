# Doxygen documentation: cmake -DTK4CPP_BUILD_DOCS=ON ... && cmake --build . --target docs
# The result is written to <build>/docs/html, which the GitHub Pages workflow publishes to the
# gh-pages branch (see .github/workflows/docs.yml).
find_package(Doxygen REQUIRED OPTIONAL_COMPONENTS dot)

# Pages: the main page, the repository README and TODO, and the project status documents.
# The module headers are documented with their include path stripped, so classes show up as
# "TK4CPP/Utility/Version.h" rather than a build-machine path.
# Doxygen's INPUT is a space-separated string, so build it as one string (not a CMake list).
set(TK4CPP_DOXYGEN_INPUT "\"${PROJECT_SOURCE_DIR}/docs/mainpage.md\" \\\n    \"${PROJECT_SOURCE_DIR}/README.md\" \\\n    \"${PROJECT_SOURCE_DIR}/TODO.md\" \\\n    \"${PROJECT_SOURCE_DIR}/docs/project\"")
set(TK4CPP_DOXYGEN_STRIP_PATHS "")

# Modules that are documented but not (yet) in the root build, see CLAUDE.md "Known problems".
set(_tk4cpp_doc_modules ${TK4CPP_KNOWN_MODULES} Scheduler)
list(REMOVE_DUPLICATES _tk4cpp_doc_modules)
foreach(_m IN LISTS _tk4cpp_doc_modules)
    if(IS_DIRECTORY "${PROJECT_SOURCE_DIR}/modules/${_m}/include")
        string(APPEND TK4CPP_DOXYGEN_INPUT " \\\n    \"${PROJECT_SOURCE_DIR}/modules/${_m}/include\"")
        string(APPEND TK4CPP_DOXYGEN_STRIP_PATHS " \\\n    \"${PROJECT_SOURCE_DIR}/modules/${_m}/include\"")
    endif()
endforeach()

if(DOXYGEN_DOT_EXECUTABLE)
    set(TK4CPP_DOXYGEN_HAVE_DOT YES)
else()
    set(TK4CPP_DOXYGEN_HAVE_DOT NO)
    message(WARNING "Graphviz 'dot' not found: @dot diagrams will be omitted from the documentation")
endif()

configure_file("${CMAKE_CURRENT_SOURCE_DIR}/Doxyfile.in" "${CMAKE_CURRENT_BINARY_DIR}/Doxyfile" @ONLY)

add_custom_target(docs
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/html"
    COMMAND Doxygen::doxygen "${CMAKE_CURRENT_BINARY_DIR}/Doxyfile"
    COMMAND ${CMAKE_COMMAND} -E touch "${CMAKE_CURRENT_BINARY_DIR}/html/.nojekyll"
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    COMMENT "Generating the TK4CPP API documentation with Doxygen"
    VERBATIM)
