# PropertiesFile module: reads, edits, manipulates and writes Java-style .properties files.
# Framework-native and dependency-free: the parser and writer are part of the module.

tk4cpp_add_module(
    NAME        PropertiesFile
    DESCRIPTION "Java-style .properties files: parse, edit, merge and save with comments and layout preserved"
    SOURCES     src/Error.cpp src/Codec.cpp src/Document.cpp
)
