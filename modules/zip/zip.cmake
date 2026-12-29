# Archive create, extract and list backed by libzip, toggled by `VARN_ENABLE_ZIP`, which the runtime without Lua holds, so a host reaches them from C++.

list(APPEND VARN_INCLUDE_DIRS "${CMAKE_CURRENT_LIST_DIR}/include")
list(APPEND VARN_CORE_SOURCES "${CMAKE_CURRENT_LIST_DIR}/src/ZipModule.cpp")
list(APPEND VARN_RUNTIME_SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/src/ZipArchive.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/src/ZipPath.cpp"
)

if(VARN_ENABLE_ZIP)
    set(VARN_NEEDS_ZIP ON)
endif()
