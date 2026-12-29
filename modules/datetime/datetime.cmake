# The `datetime` module provides calendar arithmetic plus ISO-8601 parsing and formatting backed by the `date.h` library, through the class `Datetime` that the runtime without Lua holds, so a host reaches it from C++.

list(APPEND VARN_INCLUDE_DIRS "${CMAKE_CURRENT_LIST_DIR}/include")
list(APPEND VARN_CORE_SOURCES "${CMAKE_CURRENT_LIST_DIR}/src/DatetimeModule.cpp")
list(APPEND VARN_RUNTIME_SOURCES "${CMAKE_CURRENT_LIST_DIR}/src/Datetime.cpp")

set(VARN_NEEDS_DATE ON)
