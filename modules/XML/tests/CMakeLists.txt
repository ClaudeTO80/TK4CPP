# One test executable per module; the suite that matches the selected backend (TK4CPP_XML_BACKEND) is built.
if(TK4CPP_XML_BACKEND STREQUAL "TINYXML2")
    set(_xml_test_sources XmlTinyXml2Test.cpp)
else()
    set(_xml_test_sources XmlLibxml2Test.cpp)
endif()

tk4cpp_add_tests(
    MODULE  XML
    SOURCES ${_xml_test_sources}
)
