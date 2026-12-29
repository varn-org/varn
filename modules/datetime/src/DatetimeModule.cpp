#include "varn/datetime/DatetimeModule.h"

#include "varn/datetime/Datetime.h"

#include <lua.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <exception>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace varn::datetime
{

namespace
{
constexpr char kDatetimeMeta[] = "varn.datetime";

class DatetimeLua
{
public:
    // Pushes the value that a call of the C++ class answers, and turns a failure it reports into a Lua error with its sentence.
    template <typename Produce>
    static int pushResult(lua_State* L, Produce produce)
    {
        try
        {
            push(L, produce());
        }
        catch (const std::exception& ex)
        {
            return luaL_error(L, "%s", ex.what());
        }

        return 1;
    }

    static const Datetime& check(lua_State* L, int index)
    {
        return *static_cast<const Datetime*>(luaL_checkudata(L, index, kDatetimeMeta));
    }

    static void push(lua_State* L, const Datetime& value)
    {
        new (lua_newuserdatauv(L, sizeof(Datetime), 0)) Datetime(value);
        luaL_getmetatable(L, kDatetimeMeta);
        lua_setmetatable(L, -2);
    }

    static void push(lua_State* L, const std::string& value)
    {
        lua_pushlstring(L, value.data(), value.size());
    }

    static void push(lua_State* L, const Datetime::Fields& value)
    {
        lua_createtable(L, 0, 10);
        setInteger(L, "year", value.year);
        setInteger(L, "month", value.month);
        setInteger(L, "day", value.day);
        setInteger(L, "hour", value.hour);
        setInteger(L, "minute", value.minute);
        setInteger(L, "second", value.second);
        setInteger(L, "millis", value.millis);
        setInteger(L, "weekday", value.weekday);
        setInteger(L, "yearday", value.yearday);
        setInteger(L, "offset", value.offset);
    }

    static int pushInteger(lua_State* L, lua_Integer value)
    {
        lua_pushinteger(L, value);
        return 1;
    }

    // Finds the unit that a script names in the names of the call, or answers nothing for any other name.
    template <std::size_t Count>
    static std::optional<Datetime::Unit> findUnit(std::string_view name, const std::array<std::pair<std::string_view, Datetime::Unit>, Count>& names)
    {
        for (const auto& [text, unit] : names)
        {
            if (text == name)
            {
                return unit;
            }
        }

        return std::nullopt;
    }

    // Reads the unit of `startOf` and `endOf`.
    static std::optional<Datetime::Unit> readUnit(lua_State* L, int index)
    {
        static constexpr std::array<std::pair<std::string_view, Datetime::Unit>, 7> kNames{{
            {"year", Datetime::Unit::Year},
            {"month", Datetime::Unit::Month},
            {"week", Datetime::Unit::Week},
            {"day", Datetime::Unit::Day},
            {"hour", Datetime::Unit::Hour},
            {"minute", Datetime::Unit::Minute},
            {"second", Datetime::Unit::Second},
        }};
        return findUnit(luaL_checkstring(L, index), kNames);
    }

    // Reads the unit of `diffIn`.
    static std::optional<Datetime::Unit> readDifferenceUnit(lua_State* L, int index)
    {
        static constexpr std::array<std::pair<std::string_view, Datetime::Unit>, 8> kNames{{
            {"millis", Datetime::Unit::Millis},
            {"seconds", Datetime::Unit::Second},
            {"minutes", Datetime::Unit::Minute},
            {"hours", Datetime::Unit::Hour},
            {"days", Datetime::Unit::Day},
            {"weeks", Datetime::Unit::Week},
            {"months", Datetime::Unit::Month},
            {"years", Datetime::Unit::Year},
        }};
        return findUnit(luaL_checkstring(L, index), kNames);
    }

    static Datetime::Fields readFields(lua_State* L, int table)
    {
        Datetime::Fields fields;
        fields.year = requiredField(L, table, "year");
        fields.month = requiredField(L, table, "month");
        fields.day = requiredField(L, table, "day");
        fields.hour = optionalField(L, table, "hour").value_or(0);
        fields.minute = optionalField(L, table, "minute").value_or(0);
        fields.second = optionalField(L, table, "second").value_or(0);
        fields.millis = optionalField(L, table, "millis").value_or(0);
        fields.offset = optionalField(L, table, "offset").value_or(0);
        return fields;
    }

    static Datetime::Delta readDelta(lua_State* L, int table)
    {
        luaL_checktype(L, table, LUA_TTABLE);
        checkDeltaKeys(L, table);

        Datetime::Delta delta;
        delta.years = optionalField(L, table, "years").value_or(0);
        delta.months = optionalField(L, table, "months").value_or(0);
        delta.weeks = optionalField(L, table, "weeks").value_or(0);
        delta.days = optionalField(L, table, "days").value_or(0);
        delta.hours = optionalField(L, table, "hours").value_or(0);
        delta.minutes = optionalField(L, table, "minutes").value_or(0);
        delta.seconds = optionalField(L, table, "seconds").value_or(0);
        delta.millis = optionalField(L, table, "millis").value_or(0);
        return delta;
    }

private:
    static void setInteger(lua_State* L, const char* key, lua_Integer value)
    {
        lua_pushinteger(L, value);
        lua_setfield(L, -2, key);
    }

    // Reads an integer field of a table, or nothing when it is absent, naming the key when it holds anything else.
    static std::optional<lua_Integer> optionalField(lua_State* L, int table, const char* key)
    {
        lua_getfield(L, table, key);
        if (lua_isnil(L, -1))
        {
            lua_pop(L, 1);
            return std::nullopt;
        }

        int isInteger = 0;
        const lua_Integer value = lua_tointegerx(L, -1, &isInteger);
        if (isInteger == 0)
        {
            luaL_error(L, "The field \"%s\" must be an integer.", key);
        }

        lua_pop(L, 1);
        return value;
    }

    static lua_Integer requiredField(lua_State* L, int table, const char* key)
    {
        const std::optional<lua_Integer> value = optionalField(L, table, key);
        if (!value)
        {
            luaL_error(L, "The call \"fromFields\" requires the \"%s\" field.", key);
        }

        return *value;
    }

    // Refuses a key of a shift that names no unit, so a misspelled unit never shifts by nothing.
    static void checkDeltaKeys(lua_State* L, int table)
    {
        static constexpr std::array<std::string_view, 8> kUnits{"years", "months", "weeks", "days", "hours", "minutes", "seconds", "millis"};

        lua_pushnil(L);
        while (lua_next(L, table) != 0)
        {
            lua_pop(L, 1);
            std::size_t length = 0;
            const char* name = lua_type(L, -1) == LUA_TSTRING ? lua_tolstring(L, -1, &length) : nullptr;
            if (name == nullptr || std::find(kUnits.begin(), kUnits.end(), std::string_view(name, length)) == kUnits.end())
            {
                luaL_error(L, "The delta \"%s\" names no unit. Use \"years\", \"months\", \"weeks\", \"days\", \"hours\", \"minutes\", \"seconds\" or \"millis\".", luaL_tolstring(L, -1, nullptr));
            }
        }
    }
};
} // namespace

int DatetimeModule::luaNow(lua_State* L)
{
    return DatetimeLua::pushResult(L, []
                                   { return Datetime::now(); });
}

int DatetimeModule::luaFromUnix(lua_State* L)
{
    const lua_Number seconds = luaL_checknumber(L, 1);
    return DatetimeLua::pushResult(L, [seconds]
                                   { return Datetime::fromUnix(seconds); });
}

int DatetimeModule::luaFromMillis(lua_State* L)
{
    const lua_Integer millis = luaL_checkinteger(L, 1);
    return DatetimeLua::pushResult(L, [millis]
                                   { return Datetime::fromMillis(millis); });
}

int DatetimeModule::luaParse(lua_State* L)
{
    std::size_t length = 0;
    const char* data = luaL_checklstring(L, 1, &length);
    const std::string_view text(data, length);
    return DatetimeLua::pushResult(L, [text]
                                   { return Datetime::parse(text); });
}

int DatetimeModule::luaFromFields(lua_State* L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    const Datetime::Fields fields = DatetimeLua::readFields(L, 1);
    return DatetimeLua::pushResult(L, [&fields]
                                   { return Datetime::fromFields(fields); });
}

int DatetimeModule::luaMin(lua_State* L)
{
    const int count = lua_gettop(L);
    if (count < 1)
    {
        return luaL_error(L, "The call \"min\" requires at least one datetime.");
    }

    Datetime best = DatetimeLua::check(L, 1);
    for (int i = 2; i <= count; ++i)
    {
        best = std::min(best, DatetimeLua::check(L, i));
    }

    DatetimeLua::push(L, best);
    return 1;
}

int DatetimeModule::luaMax(lua_State* L)
{
    const int count = lua_gettop(L);
    if (count < 1)
    {
        return luaL_error(L, "The call \"max\" requires at least one datetime.");
    }

    Datetime best = DatetimeLua::check(L, 1);
    for (int i = 2; i <= count; ++i)
    {
        best = std::max(best, DatetimeLua::check(L, i));
    }

    DatetimeLua::push(L, best);
    return 1;
}

int DatetimeModule::methodUnix(lua_State* L)
{
    return DatetimeLua::pushInteger(L, DatetimeLua::check(L, 1).unixSeconds());
}

int DatetimeModule::methodMillis(lua_State* L)
{
    return DatetimeLua::pushInteger(L, DatetimeLua::check(L, 1).millis());
}

int DatetimeModule::methodIso(lua_State* L)
{
    const Datetime& self = DatetimeLua::check(L, 1);
    const lua_Integer offset = luaL_optinteger(L, 2, 0);
    return DatetimeLua::pushResult(L, [&self, offset]
                                   { return self.iso(offset); });
}

int DatetimeModule::methodFormat(lua_State* L)
{
    const Datetime& self = DatetimeLua::check(L, 1);
    const std::string pattern = luaL_optstring(L, 2, "%Y-%m-%dT%H:%M:%SZ");
    const lua_Integer offset = luaL_optinteger(L, 3, 0);
    return DatetimeLua::pushResult(L, [&self, &pattern, offset]
                                   { return self.format(pattern, offset); });
}

int DatetimeModule::methodFields(lua_State* L)
{
    const Datetime& self = DatetimeLua::check(L, 1);
    const lua_Integer offset = luaL_optinteger(L, 2, 0);
    return DatetimeLua::pushResult(L, [&self, offset]
                                   { return self.fields(offset); });
}

int DatetimeModule::methodYear(lua_State* L)
{
    return DatetimeLua::pushInteger(L, DatetimeLua::check(L, 1).fields().year);
}

int DatetimeModule::methodMonth(lua_State* L)
{
    return DatetimeLua::pushInteger(L, DatetimeLua::check(L, 1).fields().month);
}

int DatetimeModule::methodDay(lua_State* L)
{
    return DatetimeLua::pushInteger(L, DatetimeLua::check(L, 1).fields().day);
}

int DatetimeModule::methodHour(lua_State* L)
{
    return DatetimeLua::pushInteger(L, DatetimeLua::check(L, 1).fields().hour);
}

int DatetimeModule::methodMinute(lua_State* L)
{
    return DatetimeLua::pushInteger(L, DatetimeLua::check(L, 1).fields().minute);
}

int DatetimeModule::methodSecond(lua_State* L)
{
    return DatetimeLua::pushInteger(L, DatetimeLua::check(L, 1).fields().second);
}

int DatetimeModule::methodWeekday(lua_State* L)
{
    return DatetimeLua::pushInteger(L, DatetimeLua::check(L, 1).fields().weekday);
}

int DatetimeModule::methodYearday(lua_State* L)
{
    return DatetimeLua::pushInteger(L, DatetimeLua::check(L, 1).fields().yearday);
}

int DatetimeModule::methodWeekdayName(lua_State* L)
{
    DatetimeLua::push(L, DatetimeLua::check(L, 1).weekdayName());
    return 1;
}

int DatetimeModule::methodMonthName(lua_State* L)
{
    DatetimeLua::push(L, DatetimeLua::check(L, 1).monthName());
    return 1;
}

int DatetimeModule::methodIsLeapYear(lua_State* L)
{
    lua_pushboolean(L, DatetimeLua::check(L, 1).isLeapYear());
    return 1;
}

int DatetimeModule::methodDaysInMonth(lua_State* L)
{
    return DatetimeLua::pushInteger(L, DatetimeLua::check(L, 1).daysInMonth());
}

int DatetimeModule::methodAdd(lua_State* L)
{
    const Datetime& self = DatetimeLua::check(L, 1);
    const Datetime::Delta delta = DatetimeLua::readDelta(L, 2);
    return DatetimeLua::pushResult(L, [&self, &delta]
                                   { return self.add(delta); });
}

int DatetimeModule::methodSubtract(lua_State* L)
{
    const Datetime& self = DatetimeLua::check(L, 1);
    const Datetime::Delta delta = DatetimeLua::readDelta(L, 2);
    return DatetimeLua::pushResult(L, [&self, &delta]
                                   { return self.subtract(delta); });
}

int DatetimeModule::methodDiff(lua_State* L)
{
    const Datetime& self = DatetimeLua::check(L, 1);
    return DatetimeLua::pushInteger(L, self.diffIn(DatetimeLua::check(L, 2), Datetime::Unit::Second));
}

int DatetimeModule::methodDiffIn(lua_State* L)
{
    const Datetime& self = DatetimeLua::check(L, 1);
    const Datetime& other = DatetimeLua::check(L, 2);
    const std::optional<Datetime::Unit> unit = DatetimeLua::readDifferenceUnit(L, 3);
    if (!unit)
    {
        return luaL_error(L, "The \"diffIn\" unit must be one of \"millis\", \"seconds\", \"minutes\", \"hours\", \"days\", \"weeks\", \"months\", \"years\".");
    }

    return DatetimeLua::pushInteger(L, self.diffIn(other, *unit));
}

int DatetimeModule::methodStartOf(lua_State* L)
{
    const Datetime& self = DatetimeLua::check(L, 1);
    const std::optional<Datetime::Unit> unit = DatetimeLua::readUnit(L, 2);
    if (!unit)
    {
        return luaL_error(L, "The \"startOf\" unit must be one of \"year\", \"month\", \"week\", \"day\", \"hour\", \"minute\", \"second\".");
    }

    return DatetimeLua::pushResult(L, [&self, &unit]
                                   { return self.startOf(*unit); });
}

int DatetimeModule::methodEndOf(lua_State* L)
{
    const Datetime& self = DatetimeLua::check(L, 1);
    const std::optional<Datetime::Unit> unit = DatetimeLua::readUnit(L, 2);
    if (!unit)
    {
        return luaL_error(L, "The \"endOf\" unit must be one of \"year\", \"month\", \"week\", \"day\", \"hour\", \"minute\", \"second\".");
    }

    return DatetimeLua::pushResult(L, [&self, &unit]
                                   { return self.endOf(*unit); });
}

int DatetimeModule::metaToString(lua_State* L)
{
    DatetimeLua::push(L, DatetimeLua::check(L, 1).iso());
    return 1;
}

int DatetimeModule::metaEq(lua_State* L)
{
    lua_pushboolean(L, DatetimeLua::check(L, 1) == DatetimeLua::check(L, 2));
    return 1;
}

int DatetimeModule::metaLt(lua_State* L)
{
    lua_pushboolean(L, DatetimeLua::check(L, 1) < DatetimeLua::check(L, 2));
    return 1;
}

int DatetimeModule::metaLe(lua_State* L)
{
    lua_pushboolean(L, DatetimeLua::check(L, 1) <= DatetimeLua::check(L, 2));
    return 1;
}

int DatetimeModule::luaOpen(lua_State* L)
{
    if (luaL_newmetatable(L, kDatetimeMeta))
    {
        lua_pushcfunction(L, &DatetimeModule::metaToString);
        lua_setfield(L, -2, "__tostring");
        lua_pushcfunction(L, &DatetimeModule::metaEq);
        lua_setfield(L, -2, "__eq");
        lua_pushcfunction(L, &DatetimeModule::metaLt);
        lua_setfield(L, -2, "__lt");
        lua_pushcfunction(L, &DatetimeModule::metaLe);
        lua_setfield(L, -2, "__le");

        lua_newtable(L);

        const luaL_Reg methods[] = {
            {"unix", &DatetimeModule::methodUnix},
            {"millis", &DatetimeModule::methodMillis},
            {"iso", &DatetimeModule::methodIso},
            {"format", &DatetimeModule::methodFormat},
            {"fields", &DatetimeModule::methodFields},
            {"year", &DatetimeModule::methodYear},
            {"month", &DatetimeModule::methodMonth},
            {"day", &DatetimeModule::methodDay},
            {"hour", &DatetimeModule::methodHour},
            {"minute", &DatetimeModule::methodMinute},
            {"second", &DatetimeModule::methodSecond},
            {"weekday", &DatetimeModule::methodWeekday},
            {"yearday", &DatetimeModule::methodYearday},
            {"weekdayName", &DatetimeModule::methodWeekdayName},
            {"monthName", &DatetimeModule::methodMonthName},
            {"isLeapYear", &DatetimeModule::methodIsLeapYear},
            {"daysInMonth", &DatetimeModule::methodDaysInMonth},
            {"add", &DatetimeModule::methodAdd},
            {"subtract", &DatetimeModule::methodSubtract},
            {"diff", &DatetimeModule::methodDiff},
            {"diffIn", &DatetimeModule::methodDiffIn},
            {"startOf", &DatetimeModule::methodStartOf},
            {"endOf", &DatetimeModule::methodEndOf},
            {nullptr, nullptr},
        };
        luaL_setfuncs(L, methods, 0);

        lua_setfield(L, -2, "__index");
    }
    lua_pop(L, 1);

    const luaL_Reg functions[] = {
        {"now", &DatetimeModule::luaNow},
        {"fromUnix", &DatetimeModule::luaFromUnix},
        {"fromMillis", &DatetimeModule::luaFromMillis},
        {"parse", &DatetimeModule::luaParse},
        {"fromFields", &DatetimeModule::luaFromFields},
        {"min", &DatetimeModule::luaMin},
        {"max", &DatetimeModule::luaMax},
        {nullptr, nullptr},
    };
    luaL_newlib(L, functions);
    return 1;
}

void DatetimeModule::install(lua_State* L)
{
    luaL_requiref(L, "datetime", &DatetimeModule::luaOpen, 1);
    lua_pop(L, 1);
}

} // namespace varn::datetime
