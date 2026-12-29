#include "varn/log/Log.h"

#include <gtest/gtest.h>

#include <string>

namespace varn::log
{

// The format reaches the terminal, where a record becomes one JSON object on its own line and the text comes back once the format is text again.
TEST(LogTerminal, TheJsonFormatWritesOneObjectPerLine)
{
    Log::setName("server");
    Log::setFormat(Format::Json);
    testing::internal::CaptureStdout();
    Log::emit(Level::Info, "Ready \"now\"");
    const std::string json = testing::internal::GetCapturedStdout();

    Log::setFormat(Format::Text);
    testing::internal::CaptureStdout();
    Log::emit(Level::Info, "Ready again");
    const std::string text = testing::internal::GetCapturedStdout();
    Log::setName("app");

    EXPECT_TRUE(json.starts_with(R"({"time":")")) << json;
    EXPECT_TRUE(json.ends_with(R"(","level":"info","name":"server","message":"Ready \"now\""})"
                               "\n"))
        << json;
    EXPECT_TRUE(text.ends_with("] Ready again\n")) << text;
    EXPECT_EQ(text.find('{'), std::string::npos) << text;
}

} // namespace varn::log
