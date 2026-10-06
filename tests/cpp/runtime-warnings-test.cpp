#include "varn/log/Log.h"
#include "varn/runtime/Runtime.h"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

namespace varn::runtime
{

namespace
{
class WarningsTestHelpers
{
public:
    // Runs a chunk and answers the warnings that reached the log while it ran.
    static std::vector<std::string> warnings(const std::string& source)
    {
        // Another test may have raised the level of the log, which is shared by the process, so this one lets warnings through and gives back the default level, which lets every line through.
        log::Log::setLevel(log::Level::Warn);
        std::vector<std::string> found;
        // clang-format off
        log::Log::setSink([&found](log::Level level, std::string_view line)
        {
            if (level == log::Level::Warn)
            {
                found.emplace_back(line);
            }
        });
        // clang-format on
        Scheduler scheduler;
        {
            Runtime runtime(scheduler, std::vector<std::string>{"varn"});
            EXPECT_EQ(runtime.runString(source, "=warnings"), 0);
        }
        log::Log::setSink({});
        log::Log::setLevel(log::Level::Debug);
        return found;
    }
};
} // namespace

// A warning reaches the log as one line, with its pieces joined, while the controls turn the warnings off and on again.
TEST(RuntimeWarnings, AWarningReachesTheLogAsOneLine)
{
    const auto found = WarningsTestHelpers::warnings("warn('Slow ', 'tick') warn('@off') warn('Hidden') warn('@on') warn('Shown')");

    ASSERT_EQ(found.size(), 2U);
    EXPECT_NE(found[0].find("Lua warning: Slow tick"), std::string::npos);
    EXPECT_NE(found[1].find("Lua warning: Shown"), std::string::npos);
}

} // namespace varn::runtime
