#pragma once

#include <compare>
#include <cstdint>
#include <string>
#include <string_view>

namespace varn::datetime
{

class Datetime
{
public:
    enum class Unit
    {
        Millis,
        Second,
        Minute,
        Hour,
        Day,
        Week,
        Month,
        Year,
    };

    struct Fields
    {
        std::int64_t year = 0;
        std::int64_t month = 1;
        std::int64_t day = 1;
        std::int64_t hour = 0;
        std::int64_t minute = 0;
        std::int64_t second = 0;
        std::int64_t millis = 0;
        std::int64_t offset = 0;
        std::int64_t weekday = 0;
        std::int64_t yearday = 0;
    };

    struct Delta
    {
        std::int64_t years = 0;
        std::int64_t months = 0;
        std::int64_t weeks = 0;
        std::int64_t days = 0;
        std::int64_t hours = 0;
        std::int64_t minutes = 0;
        std::int64_t seconds = 0;
        std::int64_t millis = 0;
    };

    static Datetime now();
    static Datetime fromUnix(double seconds);
    static Datetime fromMillis(std::int64_t millis);
    static Datetime fromFields(const Fields& fields);
    static Datetime parse(std::string_view text);

    std::int64_t unixSeconds() const;
    std::int64_t millis() const;
    Fields fields(std::int64_t offset = 0) const;
    std::string iso(std::int64_t offset = 0) const;
    std::string format(const std::string& pattern, std::int64_t offset = 0) const;
    std::string weekdayName() const;
    std::string monthName() const;
    bool isLeapYear() const;
    int daysInMonth() const;

    Datetime add(const Delta& delta) const;
    Datetime subtract(const Delta& delta) const;
    std::int64_t diffIn(const Datetime& other, Unit unit) const;
    Datetime startOf(Unit unit) const;
    Datetime endOf(Unit unit) const;

    friend auto operator<=>(const Datetime&, const Datetime&) = default;

private:
    explicit Datetime(std::int64_t instant);

    std::int64_t instant;
};

} // namespace varn::datetime
