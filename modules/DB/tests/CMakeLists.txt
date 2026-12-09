# Format suites are built only when their format is built into TK4CPP::DB (see modules/DB/CMakeLists.txt).
set(_db_tests
    DbTest.cpp DbQueryTest.cpp DbStatementCacheTest.cpp DbTransactionTest.cpp DbRecordTest.cpp
    DbRecordIOTest.cpp DbRecordDocumentTest.cpp)
if(TK4CPP_DB_HAS_CSV)
    list(APPEND _db_tests DbCsvDocumentTest.cpp)
endif()
if(TK4CPP_DB_HAS_JSON)
    list(APPEND _db_tests DbJsonDocumentTest.cpp)
endif()
if(TK4CPP_DB_HAS_XML)
    list(APPEND _db_tests DbXmlDocumentTest.cpp)
endif()

tk4cpp_add_tests(
    MODULE  DB
    SOURCES ${_db_tests}
)
