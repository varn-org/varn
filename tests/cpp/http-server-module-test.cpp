#include "varn/runtime/Runtime.h"
#include "varn/runtime/Scheduler.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <string>

namespace varn::http
{

namespace
{

// Runs the Lua functions of the server in a runtime, whose options the variables of the environment set.
class HttpServerModuleTest : public ::testing::Test
{
protected:
    varn::runtime::Scheduler scheduler;
    varn::runtime::Runtime runtime{scheduler, {"http_server_module_test"}};
};

} // namespace

TEST_F(HttpServerModuleTest, RefusesAPortVariableThatIsNotAPort)
{
#if defined(_WIN32)
    _putenv_s("VARN_PORT", "80abc");
#else
    ::setenv("VARN_PORT", "80abc", 1);
#endif

    std::string error;
    const bool ran = runtime.runStringWithoutEventLoop("require('http').createServer(function() end):listen({ host = '127.0.0.1', port = 0 })", "port", error);

#if defined(_WIN32)
    _putenv_s("VARN_PORT", "");
#else
    ::unsetenv("VARN_PORT");
#endif

    EXPECT_FALSE(ran);
    EXPECT_NE(error.find("The variable \"VARN_PORT\" must be a port from 1 to 65535, not \"80abc\"."), std::string::npos) << error;
}

} // namespace varn::http
