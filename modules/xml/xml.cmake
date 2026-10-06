# The `xml` module is a standalone `require("xml")` module plus the serializer used by HTTP responses, on top of a document of C++ values that the runtime without Lua holds, so a host reads and writes XML from C++.

varn_driver_option(VARN_XML_DRIVER PUGIXML "XML document backend" PUGIXML DUMMY)

list(APPEND VARN_INCLUDE_DIRS "${CMAKE_CURRENT_LIST_DIR}/include")
list(APPEND VARN_CORE_SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/src/XmlModule.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/src/XmlSerializer.cpp"
)
list(APPEND VARN_RUNTIME_SOURCES "${CMAKE_CURRENT_LIST_DIR}/src/XmlCharacters.cpp")

if(VARN_XML_DRIVER STREQUAL "PUGIXML")
    list(APPEND VARN_RUNTIME_SOURCES "${CMAKE_CURRENT_LIST_DIR}/src/drivers/pugixml/PugixmlXmlDocument.cpp")
    set(VARN_NEEDS_PUGIXML ON)
else()
    list(APPEND VARN_RUNTIME_SOURCES "${CMAKE_CURRENT_LIST_DIR}/src/drivers/dummy/DummyXmlDocument.cpp")
endif()

varn_register_driver(XML "${VARN_XML_DRIVER}")
