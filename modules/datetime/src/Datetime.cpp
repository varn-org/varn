#include "varn/datetime/Datetime.h"

#include <date/date.h>

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <optional>
#include <stdexcept>

namespace varn::datetime
{

namespace
{
// Every unit holds 64 bits, since a standard library may count minutes and hours in 32 bits, which the minutes of the supported years overflow.
using Millis = std::chrono::duration<std::int64_t, std::milli>;
using Minutes = std::chrono::duration<std::int64_t, std::ratio<60>>;
using Hours = std::chrono::duration<std::int64_t, std::ratio<3600>>;
using TimePoint = date::sys_time<Millis>;

class DatetimeCalendar
{
public:
    // The supported instants are those of the years ISO 8601 writes with four digits, which every calendar step handles without overflow.
    static constexpr int kMinYear = 0;
    static constexpr int kMaxYear = 9999;
    static constexpr std::int64_t kMinMillis = std::chrono::duration_cast<Millis>(date::sys_days{date::year{kMinYear} / date::January / 1}.time_since_epoch()).count();
    static constexpr std::int64_t kMaxMillis = std::chrono::duration_cast<Millis>(date::sys_days{date::year{kMaxYear + 1} / date::January / 1}.time_since_epoch()).count() - 1;
    static constexpr const char* kOutsideYears = "The instant lies outside the supported years 0000 to 9999.";

    static constexpr std::int64_t kMinuteMillis = 60000;
    static constexpr std::int64_t kHourMillis = 60 * kMinuteMillis;
    static constexpr std::int64_t kDayMillis = 24 * kHourMillis;
    static constexpr std::int64_t kWeekMillis = 7 * kDayMillis;

    // A fixed offset lies within a day on either side of UTC.
    static constexpr std::int64_t kMaxOffsetMinutes = 24 * 60 - 1;

    struct Bounds
    {
        TimePoint start;
        TimePoint next;
    };

    static TimePoint toTimePoint(std::int64_t millis)
    {
        return TimePoint{Millis{millis}};
    }

    static date::sys_days dayOf(std::int64_t millis)
    {
        return std::chrono::floor<date::days>(toTimePoint(millis));
    }

    // Answers the instant as the wall clock of a fixed offset shows it.
    static TimePoint shifted(std::int64_t millis, std::int64_t offset)
    {
        if (offset < -kMaxOffsetMinutes || offset > kMaxOffsetMinutes)
        {
            throw std::runtime_error("An offset must lie from " + std::to_string(-kMaxOffsetMinutes) + " to " + std::to_string(kMaxOffsetMinutes) + " minutes, not " + std::to_string(offset) + ".");
        }

        return toTimePoint(millis) + Minutes{offset};
    }

    // Answers the instant of a day of the calendar at a time of day, written with an offset from UTC, in milliseconds since the epoch.
    static std::int64_t civilMillis(const date::year_month_day& ymd, std::int64_t hour, std::int64_t minute, std::int64_t second, std::int64_t millis, std::int64_t offsetMinutes)
    {
        const TimePoint local = TimePoint{date::sys_days{ymd}} + Hours{hour} + Minutes{minute} + std::chrono::duration<std::int64_t>{second} + Millis{millis};
        return (local - Minutes{offsetMinutes}).time_since_epoch().count();
    }

    static std::string twoDigits(std::int64_t value)
    {
        std::string out = std::to_string(value);
        if (out.size() < 2)
        {
            out.insert(out.begin(), '0');
        }

        return out;
    }

    static std::string offsetSuffix(std::int64_t offsetMinutes)
    {
        if (offsetMinutes == 0)
        {
            return "Z";
        }

        const char sign = offsetMinutes < 0 ? '-' : '+';
        const std::int64_t magnitude = offsetMinutes < 0 ? -offsetMinutes : offsetMinutes;

        return std::string(1, sign) + twoDigits(magnitude / 60) + ":" + twoDigits(magnitude % 60);
    }

    static void checkField(const char* name, std::int64_t value, std::int64_t low, std::int64_t high)
    {
        if (value < low || value > high)
        {
            throw std::runtime_error("The field \"" + std::string(name) + "\" must lie from " + std::to_string(low) + " to " + std::to_string(high) + ", not " + std::to_string(value) + ".");
        }
    }

    // Refuses a delta larger than the span of the supported years in its own unit, since it always leaves them, so every sum of a shift stays far inside the calendar types.
    static void checkDelta(const char* name, std::int64_t value, std::int64_t unitMillis)
    {
        const std::int64_t bound = (kMaxMillis - kMinMillis) / unitMillis;
        if (value < -bound || value > bound)
        {
            throw std::runtime_error("The delta \"" + std::string(name) + "\" moves the instant outside the supported years 0000 to 9999.");
        }
    }

    // Moves the instant by the delta, forward with the sign 1 and back with -1: the calendar units first, then the units of a fixed length.
    static std::int64_t shift(std::int64_t millis, const Datetime::Delta& delta, int sign)
    {
        // A calendar unit is bounded by its shortest length, so no delta that could still land inside the supported years is refused.
        checkDelta("years", delta.years, 365 * kDayMillis);
        checkDelta("months", delta.months, 28 * kDayMillis);
        checkDelta("weeks", delta.weeks, kWeekMillis);
        checkDelta("days", delta.days, kDayMillis);
        checkDelta("hours", delta.hours, kHourMillis);
        checkDelta("minutes", delta.minutes, kMinuteMillis);
        checkDelta("seconds", delta.seconds, 1000);
        checkDelta("millis", delta.millis, 1);

        const TimePoint point = toTimePoint(millis);
        const date::sys_days day = std::chrono::floor<date::days>(point);
        const Millis timeOfDay = point - day;
        const date::year_month_day moved = date::year_month_day{day} + date::years{static_cast<int>(sign * delta.years)} + date::months{static_cast<int>(sign * delta.months)};

        // Snaps to the last day when the shifted month is shorter.
        const date::sys_days movedDay = moved.ok() ? date::sys_days{moved} : date::sys_days{moved.year() / moved.month() / date::last};
        const Millis fixed = Millis{delta.weeks * kWeekMillis} + Millis{delta.days * kDayMillis} + Hours{delta.hours} + Minutes{delta.minutes} + Millis{delta.seconds * 1000} + Millis{delta.millis};
        return (movedDay + timeOfDay + sign * fixed).time_since_epoch().count();
    }

    // Answers the whole months or years from the other instant to this one, negative when this one comes first.
    static std::int64_t calendarUnitsBetween(std::int64_t self, std::int64_t other, bool years)
    {
        if (self == other)
        {
            return 0;
        }

        const date::year_month_day selfDay{dayOf(self)};
        const date::year_month_day otherDay{dayOf(other)};
        const std::int64_t yearSteps = static_cast<int>(selfDay.year()) - static_cast<int>(otherDay.year());
        const std::int64_t monthSteps = yearSteps * 12 + static_cast<int>(static_cast<unsigned>(selfDay.month())) - static_cast<int>(static_cast<unsigned>(otherDay.month()));

        const int sign = self < other ? -1 : 1;
        std::int64_t steps = std::abs(years ? yearSteps : monthSteps);
        Datetime::Delta back;
        (years ? back.years : back.months) = steps;

        // The last step counts only when the instant reaches it.
        const std::int64_t moved = shift(self, back, -sign);
        if (sign > 0 ? moved < other : moved > other)
        {
            steps -= 1;
        }

        return sign * steps;
    }

    // Answers the start of the unit that holds the instant and the start of the next one.
    static Bounds bounds(std::int64_t millis, Datetime::Unit unit)
    {
        const TimePoint point = toTimePoint(millis);
        const date::sys_days day = std::chrono::floor<date::days>(point);
        const date::year_month_day ymd{day};
        switch (unit)
        {
        case Datetime::Unit::Year:
            return {date::sys_days{ymd.year() / date::January / 1}, date::sys_days{(ymd.year() + date::years{1}) / date::January / 1}};
        case Datetime::Unit::Month:
        {
            const date::year_month month = ymd.year() / ymd.month();
            return {date::sys_days{month / 1}, date::sys_days{(month + date::months{1}) / 1}};
        }
        case Datetime::Unit::Week:
        {
            const date::sys_days monday = day - (date::weekday{day} - date::Monday);
            return {monday, monday + date::days{7}};
        }
        case Datetime::Unit::Day:
            return {day, day + date::days{1}};
        case Datetime::Unit::Hour:
            return {std::chrono::floor<Hours>(point), std::chrono::floor<Hours>(point) + Hours{1}};
        case Datetime::Unit::Minute:
            return {std::chrono::floor<Minutes>(point), std::chrono::floor<Minutes>(point) + Minutes{1}};
        case Datetime::Unit::Second:
            return {std::chrono::floor<std::chrono::seconds>(point), std::chrono::floor<std::chrono::seconds>(point) + std::chrono::seconds{1}};
        case Datetime::Unit::Millis:
            break;
        }

        return {point, point + Millis{1}};
    }

    static bool readDigits(std::string_view text, std::size_t& cursor, int count, int& out)
    {
        if (cursor + count > text.size())
        {
            return false;
        }

        int value = 0;
        for (int i = 0; i < count; ++i)
        {
            const char c = text[cursor + i];
            if (c < '0' || c > '9')
            {
                return false;
            }

            value = value * 10 + (c - '0');
        }

        cursor += count;
        out = value;
        return true;
    }

    static std::optional<std::int64_t> parseIso(std::string_view text)
    {
        std::size_t begin = 0;
        std::size_t end = text.size();
        while (begin < end && (text[begin] == ' ' || text[begin] == '\t'))
        {
            ++begin;
        }
        while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t'))
        {
            --end;
        }

        const std::string_view s = text.substr(begin, end - begin);
        std::size_t cursor = 0;

        int year = 0;
        int month = 0;
        int day = 0;
        if (!readDigits(s, cursor, 4, year) || cursor >= s.size() || s[cursor++] != '-')
        {
            return std::nullopt;
        }
        if (!readDigits(s, cursor, 2, month) || cursor >= s.size() || s[cursor++] != '-')
        {
            return std::nullopt;
        }
        if (!readDigits(s, cursor, 2, day))
        {
            return std::nullopt;
        }

        int hour = 0;
        int minute = 0;
        int second = 0;
        int millisOfSecond = 0;
        if (cursor < s.size() && (s[cursor] == 'T' || s[cursor] == ' '))
        {
            ++cursor;
            if (!readDigits(s, cursor, 2, hour) || cursor >= s.size() || s[cursor++] != ':')
            {
                return std::nullopt;
            }
            if (!readDigits(s, cursor, 2, minute) || cursor >= s.size() || s[cursor++] != ':')
            {
                return std::nullopt;
            }
            if (!readDigits(s, cursor, 2, second))
            {
                return std::nullopt;
            }

            if (hour > 23 || minute > 59 || second > 59)
            {
                return std::nullopt;
            }

            if (cursor < s.size() && s[cursor] == '.')
            {
                ++cursor;
                int place = 100;
                bool any = false;
                while (cursor < s.size() && s[cursor] >= '0' && s[cursor] <= '9')
                {
                    if (place >= 1)
                    {
                        millisOfSecond += (s[cursor] - '0') * place;
                        place /= 10;
                    }
                    ++cursor;
                    any = true;
                }
                if (!any)
                {
                    return std::nullopt;
                }
            }
        }

        int offsetMinutes = 0;
        if (cursor < s.size())
        {
            const char marker = s[cursor];
            if (marker == 'Z' || marker == 'z')
            {
                ++cursor;
            }
            else if (marker == '+' || marker == '-')
            {
                ++cursor;
                int offHour = 0;
                int offMin = 0;
                if (!readDigits(s, cursor, 2, offHour))
                {
                    return std::nullopt;
                }
                if (cursor < s.size() && s[cursor] == ':')
                {
                    ++cursor;
                }
                if (!readDigits(s, cursor, 2, offMin))
                {
                    return std::nullopt;
                }

                if (offHour > 23 || offMin > 59)
                {
                    return std::nullopt;
                }

                offsetMinutes = (offHour * 60 + offMin) * (marker == '-' ? -1 : 1);
            }
            else
            {
                return std::nullopt;
            }
        }

        if (cursor != s.size())
        {
            return std::nullopt;
        }

        const date::year_month_day ymd{date::year{year}, date::month{static_cast<unsigned>(month)}, date::day{static_cast<unsigned>(day)}};
        if (!ymd.ok())
        {
            return std::nullopt;
        }

        return civilMillis(ymd, hour, minute, second, millisOfSecond, offsetMinutes);
    }
};
} // namespace

// Every instant goes through here, so none of them lies outside the supported years.
Datetime::Datetime(std::int64_t instant)
    : instant(instant)
{
    if (instant < DatetimeCalendar::kMinMillis || instant > DatetimeCalendar::kMaxMillis)
    {
        throw std::runtime_error(DatetimeCalendar::kOutsideYears);
    }
}

Datetime Datetime::now()
{
    return Datetime(std::chrono::floor<Millis>(std::chrono::system_clock::now()).time_since_epoch().count());
}

Datetime Datetime::fromUnix(double seconds)
{
    // The comparison is written so that a value that is not a number fails it too.
    const double millis = seconds * 1000.0;
    if (!(millis >= static_cast<double>(DatetimeCalendar::kMinMillis) && millis <= static_cast<double>(DatetimeCalendar::kMaxMillis)))
    {
        throw std::runtime_error(DatetimeCalendar::kOutsideYears);
    }

    return Datetime(static_cast<std::int64_t>(std::llround(millis)));
}

Datetime Datetime::fromMillis(std::int64_t millis)
{
    return Datetime(millis);
}

// Answers the instant that a wall clock shows at the offset of the fields, whose weekday and day of the year follow from the date and are not read.
Datetime Datetime::fromFields(const Fields& fields)
{
    DatetimeCalendar::checkField("year", fields.year, DatetimeCalendar::kMinYear, DatetimeCalendar::kMaxYear);
    DatetimeCalendar::checkField("month", fields.month, 1, 12);
    DatetimeCalendar::checkField("day", fields.day, 1, 31);
    DatetimeCalendar::checkField("hour", fields.hour, 0, 23);
    DatetimeCalendar::checkField("minute", fields.minute, 0, 59);
    DatetimeCalendar::checkField("second", fields.second, 0, 59);
    DatetimeCalendar::checkField("millis", fields.millis, 0, 999);
    DatetimeCalendar::checkField("offset", fields.offset, -DatetimeCalendar::kMaxOffsetMinutes, DatetimeCalendar::kMaxOffsetMinutes);

    const date::year_month_day ymd{date::year{static_cast<int>(fields.year)}, date::month{static_cast<unsigned>(fields.month)}, date::day{static_cast<unsigned>(fields.day)}};
    if (!ymd.ok())
    {
        throw std::runtime_error("The fields \"year\", \"month\" and \"day\" name no day of the calendar.");
    }

    return Datetime(DatetimeCalendar::civilMillis(ymd, fields.hour, fields.minute, fields.second, fields.millis, fields.offset));
}

Datetime Datetime::parse(std::string_view text)
{
    const std::optional<std::int64_t> millis = DatetimeCalendar::parseIso(text);
    if (!millis)
    {
        // A message ends at its first zero byte, so the quoted text does too.
        throw std::runtime_error("The text \"" + std::string(text.substr(0, text.find('\0'))) + "\" is not an ISO 8601 date and time.");
    }

    return Datetime(*millis);
}

std::int64_t Datetime::unixSeconds() const
{
    return std::chrono::floor<std::chrono::seconds>(DatetimeCalendar::toTimePoint(instant)).time_since_epoch().count();
}

std::int64_t Datetime::millis() const
{
    return instant;
}

// Answers the date and the time of day at the offset in minutes, with the weekday from 1 on Monday to 7 on Sunday and the day of the year from 1.
Datetime::Fields Datetime::fields(std::int64_t offset) const
{
    const TimePoint shifted = DatetimeCalendar::shifted(instant, offset);
    const date::sys_days day = std::chrono::floor<date::days>(shifted);
    const date::year_month_day ymd{day};
    const date::hh_mm_ss<Millis> time{shifted - day};

    Fields out;
    out.year = static_cast<int>(ymd.year());
    out.month = static_cast<unsigned>(ymd.month());
    out.day = static_cast<unsigned>(ymd.day());
    out.hour = time.hours().count();
    out.minute = time.minutes().count();
    out.second = time.seconds().count();
    out.millis = time.subseconds().count();
    out.offset = offset;
    out.weekday = date::weekday{day}.iso_encoding();
    out.yearday = (day - date::sys_days{ymd.year() / date::January / 1}).count() + 1;
    return out;
}

// Writes the instant in ISO 8601 at the offset in minutes, with its milliseconds only when it has any.
std::string Datetime::iso(std::int64_t offset) const
{
    const TimePoint shifted = DatetimeCalendar::shifted(instant, offset);
    const std::string suffix = DatetimeCalendar::offsetSuffix(offset);
    if (instant % 1000 == 0)
    {
        return date::format("%Y-%m-%dT%H:%M:%S", std::chrono::floor<std::chrono::seconds>(shifted)) + suffix;
    }

    return date::format("%Y-%m-%dT%H:%M:%S", shifted) + suffix;
}

// Writes the instant at the offset in minutes with a pattern of `strftime`, in whole seconds.
std::string Datetime::format(const std::string& pattern, std::int64_t offset) const
{
    return date::format(pattern, std::chrono::floor<std::chrono::seconds>(DatetimeCalendar::shifted(instant, offset)));
}

std::string Datetime::weekdayName() const
{
    return date::format("%A", DatetimeCalendar::dayOf(instant));
}

std::string Datetime::monthName() const
{
    return date::format("%B", DatetimeCalendar::dayOf(instant));
}

bool Datetime::isLeapYear() const
{
    return date::year_month_day{DatetimeCalendar::dayOf(instant)}.year().is_leap();
}

int Datetime::daysInMonth() const
{
    const date::year_month_day ymd{DatetimeCalendar::dayOf(instant)};
    const date::year_month_day_last last{ymd.year() / ymd.month() / date::last};
    return static_cast<int>(static_cast<unsigned>(last.day()));
}

Datetime Datetime::add(const Delta& delta) const
{
    return Datetime(DatetimeCalendar::shift(instant, delta, 1));
}

Datetime Datetime::subtract(const Delta& delta) const
{
    return Datetime(DatetimeCalendar::shift(instant, delta, -1));
}

// Answers the whole units from the other instant to this one, negative when this one comes first.
std::int64_t Datetime::diffIn(const Datetime& other, Unit unit) const
{
    const std::int64_t delta = instant - other.instant;
    switch (unit)
    {
    case Unit::Second:
        return delta / 1000;
    case Unit::Minute:
        return delta / DatetimeCalendar::kMinuteMillis;
    case Unit::Hour:
        return delta / DatetimeCalendar::kHourMillis;
    case Unit::Day:
        return delta / DatetimeCalendar::kDayMillis;
    case Unit::Week:
        return delta / DatetimeCalendar::kWeekMillis;
    case Unit::Month:
        return DatetimeCalendar::calendarUnitsBetween(instant, other.instant, false);
    case Unit::Year:
        return DatetimeCalendar::calendarUnitsBetween(instant, other.instant, true);
    case Unit::Millis:
        break;
    }

    return delta;
}

// Answers the first instant of the unit that holds this one, where a week starts on Monday.
Datetime Datetime::startOf(Unit unit) const
{
    return Datetime(DatetimeCalendar::bounds(instant, unit).start.time_since_epoch().count());
}

// Answers the last millisecond of the unit that holds this instant.
Datetime Datetime::endOf(Unit unit) const
{
    return Datetime((DatetimeCalendar::bounds(instant, unit).next - Millis{1}).time_since_epoch().count());
}

} // namespace varn::datetime
