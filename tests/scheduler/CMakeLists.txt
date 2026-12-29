# The tests of the scheduler link only the runtime without Lua, so their build proves that a C++ program uses the scheduler, the log, data views, the HTTP client and server, the sockets, the crypto primitives, archives and XML with no Lua linked, while no source of that runtime can reach a header of Lua.
# They take googletest from the list file of the C++ tests, which the root project adds first.

# A pumped event loop watches no socket and its pools may run inside the pump, so its build runs the tests of the pumped loop, while the tests of the pools need their threads and the loop of libuv.
set(VARN_SCHEDULER_TEST_SOURCES "${CMAKE_CURRENT_LIST_DIR}/scheduler-test.cpp" "${CMAKE_CURRENT_LIST_DIR}/workledger-test.cpp" "${CMAKE_CURRENT_LIST_DIR}/log-json-test.cpp")
if(VARN_EVENT_LOOP_DRIVER STREQUAL "PUMP")
    list(APPEND VARN_SCHEDULER_TEST_SOURCES "${CMAKE_CURRENT_LIST_DIR}/pumped-loop-test.cpp")
else()
    list(APPEND VARN_SCHEDULER_TEST_SOURCES "${CMAKE_CURRENT_LIST_DIR}/task-pool-test.cpp" "${CMAKE_CURRENT_LIST_DIR}/task-pool-allocation-test.cpp")
endif()

# The test of the network opens real sockets on the loopback address and takes a SHA-1, so it runs where the loop watches sockets, the sockets come from Poco and the crypto primitives are real.
if(NOT VARN_EVENT_LOOP_DRIVER STREQUAL "PUMP" AND VARN_SOCKET_DRIVER STREQUAL "POCO" AND NOT VARN_CRYPTO_DRIVER STREQUAL "DUMMY")
    list(APPEND VARN_SCHEDULER_TEST_SOURCES "${CMAKE_CURRENT_LIST_DIR}/network-test.cpp")
endif()

# The test of the HTTP server serves HTTP and WebSockets on the loopback address, so it runs where the loop watches sockets and the server comes from Poco, and it reads the text helpers of the module from its sources.
if(NOT VARN_EVENT_LOOP_DRIVER STREQUAL "PUMP" AND VARN_HTTP_SERVER_DRIVER STREQUAL "POCO")
    list(APPEND VARN_SCHEDULER_TEST_SOURCES "${CMAKE_CURRENT_LIST_DIR}/http-server-test.cpp")
endif()

# The tests of archives and XML run where the build holds their libraries.
if(VARN_ENABLE_ZIP)
    list(APPEND VARN_SCHEDULER_TEST_SOURCES "${CMAKE_CURRENT_LIST_DIR}/zip-archive-test.cpp")
endif()
if(VARN_XML_DRIVER STREQUAL "PUGIXML")
    list(APPEND VARN_SCHEDULER_TEST_SOURCES "${CMAKE_CURRENT_LIST_DIR}/xml-document-test.cpp")
endif()

# The test of the terminal reads what the log writes to the standard output, which only the desktops give the log, and needs a driver that writes there.
if(CMAKE_SYSTEM_NAME MATCHES "^(Linux|Darwin|Windows)$" AND NOT VARN_LOG_DRIVER STREQUAL "DUMMY")
    list(APPEND VARN_SCHEDULER_TEST_SOURCES "${CMAKE_CURRENT_LIST_DIR}/log-terminal-test.cpp")
endif()

add_executable(varn-scheduler-tests ${VARN_SCHEDULER_TEST_SOURCES})
target_link_libraries(varn-scheduler-tests PRIVATE varn-runtime GTest::gtest_main)
target_include_directories(varn-scheduler-tests PRIVATE "${VARN_ROOT}/modules/http/src")

add_test(NAME varn-scheduler-tests COMMAND varn-scheduler-tests)
