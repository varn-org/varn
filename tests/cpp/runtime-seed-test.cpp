#include "varn/runtime/Runtime.h"

#include <gtest/gtest.h>
#include <lua.hpp>

#include <string>
#include <vector>

namespace varn::runtime
{

namespace
{
class SeedTestHelpers
{
public:
    // Fills a table with string keys in one order and answers the order in which `pairs` walks it.
    static std::string walk(Runtime& runtime)
    {
        const std::string source = "local keys = {} "
                                   "for index = 1, 64 do keys['key' .. index] = index end "
                                   "local walked = {} "
                                   "for key in pairs(keys) do walked[#walked + 1] = key end "
                                   "return table.concat(walked, ',')";
        lua_State* L = runtime.luaState();
        EXPECT_EQ(luaL_loadbuffer(L, source.data(), source.size(), "=seed"), LUA_OK);
        EXPECT_EQ(lua_pcall(L, 0, 1, 0), LUA_OK);
        std::string walked = lua_tostring(L, -1);
        lua_pop(L, 1);
        return walked;
    }
};
} // namespace

// Two states made with one seed walk a table of string keys in the same order, which a host that replays a session needs.
TEST(RuntimeSeed, StatesWithOneSeedWalkTablesInTheSameOrder)
{
    Scheduler scheduler;
    Runtime first(scheduler, std::vector<std::string>{"varn"}, 1, Runtime::Options{.seed = 1234U});
    Runtime second(scheduler, std::vector<std::string>{"varn"}, 1, Runtime::Options{.seed = 1234U});

    EXPECT_EQ(SeedTestHelpers::walk(first), SeedTestHelpers::walk(second));
}

} // namespace varn::runtime
