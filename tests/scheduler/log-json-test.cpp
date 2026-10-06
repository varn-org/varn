#include "varn/log/JsonLine.h"

#include <gtest/gtest.h>

#include <chrono>
#include <optional>
#include <string>

namespace varn::log
{

namespace
{

class JsonLineTestTimes
{
public:
    // The time 2026-01-02T03:04:05.678Z.
    static std::chrono::system_clock::time_point sample()
    {
        const std::chrono::sys_days day = std::chrono::year(2026) / std::chrono::January / 2;
        return day + std::chrono::hours(3) + std::chrono::minutes(4) + std::chrono::seconds(5) + std::chrono::milliseconds(678);
    }
};

} // namespace

TEST(JsonLine, ARecordCarriesItsTimeLevelNameAndMessage)
{
    const std::string line = JsonLine::render(JsonLineTestTimes::sample(), Level::Warn, "server", "Ready");
    EXPECT_EQ(line, R"({"time":"2026-01-02T03:04:05.678Z","level":"warn","name":"server","message":"Ready"})");
}

TEST(JsonLine, APrintedLineCarriesNoLevel)
{
    const std::string line = JsonLine::render(JsonLineTestTimes::sample(), std::nullopt, "app", "Printed");
    EXPECT_EQ(line, R"({"time":"2026-01-02T03:04:05.678Z","name":"app","message":"Printed"})");
}

TEST(JsonLine, QuotesBackslashesAndControlCharactersAreEscaped)
{
    const std::string line = JsonLine::render(JsonLineTestTimes::sample(), Level::Info, "app", std::string("Say \"hi\"\\\n\t\x01", 12));
    EXPECT_NE(line.find(R"("message":"Say \"hi\"\\\n\t\u0001")"), std::string::npos) << line;
}

TEST(JsonLine, ValidUtf8StaysAsItIsAndInvalidBytesBecomeReplacementCharacters)
{
    const std::string valid = JsonLine::render(JsonLineTestTimes::sample(), Level::Info, "app", "Olá 😀");
    EXPECT_NE(valid.find("\"message\":\"Olá 😀\""), std::string::npos) << valid;

    // A lone continuation byte, an overlong slash, a surrogate and a cut sequence each fail on their own.
    const std::string invalid = JsonLine::render(JsonLineTestTimes::sample(), Level::Info, "app", std::string("a\x80"
                                                                                                              "b\xC0\xAF"
                                                                                                              "c\xED\xA0\x80"
                                                                                                              "d\xE2\x82",
                                                                                                              12));
    EXPECT_NE(invalid.find(R"("message":"a\ufffdb\ufffd\ufffdc\ufffd\ufffd\ufffdd\ufffd\ufffd")"), std::string::npos) << invalid;
}

} // namespace varn::log
