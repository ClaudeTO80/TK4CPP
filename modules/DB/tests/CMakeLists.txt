set(_db_tests
    DbTest.cpp DbQueryTest.cpp DbStatementCacheTest.cpp DbTransactionTest.cpp DbRecordTest.cpp
    DbRecordIOTest.cpp DbRecordDocumentTest.cpp DbCsvDocumentTest.cpp DbJsonDocumentTest.cpp)
# The XML document needs the libxml2 backend of the XML module.
if(TK4CPP_XML_BACKEND STREQUAL "LIBXML2")
    list(APPEND _db_tests DbXmlDocumentTest.cpp)
endif()

tk4cpp_add_tests(
    MODULE  DB
    SOURCES ${_db_tests}
)
