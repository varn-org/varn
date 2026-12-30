# The native unit tests are plain googletest, linked against the static core, from an archive checked against its SHA-256.

CPMAddPackage(
    NAME googletest
    VERSION 1.15.2
    URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz
    URL_HASH SHA256=7b42b4d6ed48810c5362c265a17faebe90dc2373c885e5216439d37927f02926
    OPTIONS
        "INSTALL_GTEST OFF"
        "gtest_force_shared_crt ON"
)

# The framework is built with the sanitizers of the tests, since the standard library of Apple marks its containers for the address sanitizer and a container that code without it grows breaks those marks.
varn_apply_sanitize(gtest PRIVATE)
varn_apply_sanitize(gtest_main PRIVATE)

# A pumped event loop watches no socket and the host drives it with polls, so its build runs the test of a chunk under the pumped loop, while every other test needs the loop of libuv and the drivers of the network.
if(VARN_EVENT_LOOP_DRIVER STREQUAL "PUMP")
    set(VARN_TEST_SOURCES "${CMAKE_CURRENT_LIST_DIR}/pumped-loop-test.cpp")
else()
    file(GLOB VARN_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/*.cpp")
    list(REMOVE_ITEM VARN_TEST_SOURCES "${CMAKE_CURRENT_LIST_DIR}/pumped-loop-test.cpp")
endif()

# The log of the dummy driver writes nothing, so the warnings of Lua that reach the log have no test there.
if(VARN_LOG_DRIVER STREQUAL "DUMMY")
    list(REMOVE_ITEM VARN_TEST_SOURCES "${CMAKE_CURRENT_LIST_DIR}/runtime-warnings-test.cpp")
endif()

# The test of the build of OpenSSL reads the libraries of OpenSSL, and the folders of this machine that they must not name, from a header that the configure writes: the checkout and the build tree, the source of OpenSSL with the caches of sources and packages, the home folder, the system root and the folders of the compiler and of its launcher.
if(TARGET OpenSSL::Crypto)
    set(_varn_test_folders "${VARN_ROOT}" "${CMAKE_BINARY_DIR}" "${varn_openssl_source_SOURCE_DIR}" "${CPM_SOURCE_CACHE}" "${VARN_PACKAGE_CACHE}" "$ENV{HOME}" "$ENV{USERPROFILE}" "${CMAKE_SYSROOT}")
    foreach(_varn_test_program IN ITEMS "${CMAKE_C_COMPILER}" ${CMAKE_C_COMPILER_LAUNCHER})
        find_program(_varn_test_program_path NAMES "${_varn_test_program}" NO_CACHE)
        if(_varn_test_program_path)
            cmake_path(GET _varn_test_program_path PARENT_PATH _varn_test_program_folder)
            list(APPEND _varn_test_folders "${_varn_test_program_folder}")
        endif()
    endforeach()

    set(_varn_test_folder_items "")
    foreach(_varn_test_folder IN LISTS _varn_test_folders)
        file(TO_CMAKE_PATH "${_varn_test_folder}" _varn_test_folder)
        string(REGEX REPLACE "/+$" "" _varn_test_folder "${_varn_test_folder}")
        if(_varn_test_folder)
            list(APPEND _varn_test_folder_items "R\"varn(${_varn_test_folder})varn\"")
        endif()
    endforeach()
    list(REMOVE_DUPLICATES _varn_test_folder_items)
    list(JOIN _varn_test_folder_items ", " _varn_test_folder_items)

    file(TO_CMAKE_PATH "${OPENSSL_CRYPTO_LIBRARY}" _varn_test_crypto)
    file(TO_CMAKE_PATH "${OPENSSL_SSL_LIBRARY}" _varn_test_ssl)
    get_filename_component(_varn_test_compiler "${CMAKE_C_COMPILER}" NAME)
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/openssl-build-paths.h" CONTENT [=[
#pragma once

#include <string_view>

namespace varn::tls
{

class OpenSslBuildPaths
{
public:
    static constexpr std::string_view kLibraries[]{R"varn(@_varn_test_crypto@)varn", R"varn(@_varn_test_ssl@)varn"};
    static constexpr std::string_view kMachineFolders[]{@_varn_test_folder_items@};
    static constexpr std::string_view kCompiler{R"varn(@_varn_test_compiler@)varn"};
};

} // namespace varn::tls
]=] @ONLY)
else()
    list(REMOVE_ITEM VARN_TEST_SOURCES "${CMAKE_CURRENT_LIST_DIR}/openssl-build-test.cpp")
endif()

# A process reads the roots that it trusts once, so their tests run in a program of their own, which Windows with its store of roots does not have.
list(REMOVE_ITEM VARN_TEST_SOURCES "${CMAKE_CURRENT_LIST_DIR}/system-trust-test.cpp")
if(VARN_ENABLE_TLS AND VARN_SOCKET_DRIVER STREQUAL "POCO" AND NOT WIN32)
    add_executable(varn-trust-tests "${CMAKE_CURRENT_LIST_DIR}/system-trust-test.cpp")
    target_link_libraries(varn-trust-tests PRIVATE varn-core GTest::gtest_main)
    target_include_directories(varn-trust-tests PRIVATE "${VARN_ROOT}/modules/socket/src")
    add_test(NAME varn-trust-tests COMMAND varn-trust-tests)
endif()

add_executable(varn-tests ${VARN_TEST_SOURCES})

# The `varn-core` target publishes its include dirs and defines.
# The module src dirs let the tests reach internal helpers (HTTP token/form/range, socket error texts) without widening any public API.
target_link_libraries(varn-tests PRIVATE varn-core GTest::gtest_main)
target_include_directories(varn-tests PRIVATE
    "${VARN_ROOT}/modules/http/src"
    "${VARN_ROOT}/modules/socket/src"
)
if(TARGET OpenSSL::Crypto)
    target_include_directories(varn-tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
endif()

# A sanitizer slows every instruction it watches, so the tests that assert a cost skip under one.
if(NOT VARN_SANITIZE STREQUAL "")
    target_compile_definitions(varn-tests PRIVATE VARN_TESTS_SANITIZED)
endif()

if(MSVC)
    # Match the 8 MB main-thread stack the CLI uses, so recursive code under test has the same headroom.
    target_link_options(varn-tests PRIVATE /STACK:8388608)
endif()

add_test(NAME varn-tests COMMAND varn-tests)
