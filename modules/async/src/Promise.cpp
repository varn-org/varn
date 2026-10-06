#include "varn/async/Promise.h"
#include "varn/async/AsyncModule.h"
#include "varn/runtime/Runtime.h"

#include <exception>
#include <string>
#include <tuple>
#include <utility>

namespace varn::async
{

using varn::runtime::Runtime;

constexpr const char* PromiseMeta = "varn.Promise";
constexpr const char* AwaitsKey = "varn.awaits";
constexpr const char* AwaitCountKey = "varn.awaitCount";

// Lua interns every string up to this length, so only a longer one is worth keeping for later awaiters.
constexpr std::size_t kSharedStringBytes = 40;

struct PromiseUserdata
{
    std::shared_ptr<Promise> promise;
};

int Promise::luaGc(lua_State* L)
{
    auto* userdata = static_cast<PromiseUserdata*>(luaL_checkudata(L, 1, PromiseMeta));
    userdata->promise.~shared_ptr<Promise>();
    return 0;
}

int Promise::luaAwait(lua_State* L)
{
    auto* promise = Promise::check(L, 1);
    const int outcome = promise->prepareAwait(L);
    if (outcome == -1)
    {
        return lua_yield(L, 0);
    }

    return outcome;
}

int Promise::luaIsDone(lua_State* L)
{
    auto* promise = Promise::check(L, 1);
    lua_pushboolean(L, promise->state() != Promise::State::Pending);
    return 1;
}

Promise::Promise(Runtime& runtime)
    : runtime(runtime)
{
}

// The failure a task kept and the shared string of the value are released on the loop, since the last owner of a promise may be a pool thread, and only while the loop still drives the Lua state, since `lua_close` reclaims the registry anyway.
Promise::~Promise()
{
    if ((valueRef == LUA_NOREF && failureRef == LUA_NOREF) || runtime.stopped())
    {
        return;
    }

    Runtime* owner = &runtime;
    const int valueReference = valueRef;
    const int failureReference = failureRef;
    // clang-format off
    runtime.scheduler().mainLoop().post([owner, valueReference, failureReference]
    {
        if (owner->stopped())
        {
            return;
        }

        lua_State* L = owner->luaState();
        luaL_unref(L, LUA_REGISTRYINDEX, valueReference);
        luaL_unref(L, LUA_REGISTRYINDEX, failureReference);
    });
    // clang-format on
}

void Promise::resolve(std::string resolvedValue)
{
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (phase != State::Pending)
        {
            return;
        }

        phase = State::Resolved;
        customResolved = false;
        customPush = nullptr;
        value = std::move(resolvedValue);
    }

    resumeWaitersOnMainLoop();
}

void Promise::resolveCustom(std::function<void(lua_State* L)> pushResolved)
{
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (phase != State::Pending)
        {
            return;
        }

        phase = State::Resolved;
        customResolved = true;
        value.clear();
        customPush = std::move(pushResolved);
    }

    resumeWaitersOnMainLoop();
}

void Promise::reject(std::string rejectedError)
{
    std::ignore = rejectWith(std::move(rejectedError), LUA_NOREF, nullptr, false);
}

// Rejects from any thread with a message and the code a script tells the failure apart by, which awaiters read in its table `{ code, message }`.
void Promise::reject(std::string rejectedError, varn::runtime::FailureCode code)
{
    auto pushFailure = describe(rejectedError, code);
    std::ignore = rejectWith(std::move(rejectedError), LUA_NOREF, std::move(pushFailure), false);
}

// Rejects with a failure the failure handler already received, so nothing reports it again when no one observes the rejection.
void Promise::rejectReported(std::string rejectedError)
{
    std::ignore = rejectWith(std::move(rejectedError), LUA_NOREF, nullptr, true);
}

void Promise::rejectReported(std::string rejectedError, varn::runtime::FailureCode code)
{
    auto pushFailure = describe(rejectedError, code);
    std::ignore = rejectWith(std::move(rejectedError), LUA_NOREF, std::move(pushFailure), true);
}

// Answers the function that pushes the table of a failure with a code.
Promise::PushFunction Promise::describe(const std::string& error, varn::runtime::FailureCode code)
{
    // clang-format off
    return [message = error, name = varn::runtime::FailureCodes::name(code)](lua_State* L)
    {
        lua_createtable(L, 0, 2);
        lua_pushlstring(L, name.data(), name.size());
        lua_setfield(L, -2, "code");
        lua_pushlstring(L, message.data(), message.size());
        lua_setfield(L, -2, "message");
    };
    // clang-format on
}

// Rejects with the failure at the top of the stack, the table `AsyncModule::capture` builds, a table native code describes its failure with or a bare error, and pops it.
// Awaiters receive its message and the failure itself, and the failure with the value as raised, its traceback and its frames reaches the failure handler when no one observes the rejection, unless the failure handler already received it.
void Promise::rejectFailure(lua_State* L, const char* fallback, bool alreadyReported)
{
    AsyncModule::wrapFailure(L);

    lua_getfield(L, -1, "message");
    const char* message = lua_tostring(L, -1);
    std::string text = message != nullptr ? message : fallback;
    lua_pop(L, 1);

    const int failure = luaL_ref(L, LUA_REGISTRYINDEX);
    if (!rejectWith(std::move(text), failure, nullptr, alreadyReported))
    {
        luaL_unref(L, LUA_REGISTRYINDEX, failure);
    }
}

// Rejects from any thread with a failure whose table only the thread that runs Lua can build, which `pushFailure` pushes there once, the first time an awaiter or the failure handler reads it.
void Promise::rejectCustom(std::string rejectedError, std::function<void(lua_State* L)> pushFailure, bool alreadyReported)
{
    std::ignore = rejectWith(std::move(rejectedError), LUA_NOREF, std::move(pushFailure), alreadyReported);
}

bool Promise::rejectWith(std::string rejectedError, int failure, std::function<void(lua_State* L)> pushFailure, bool alreadyReported)
{
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (phase != State::Pending)
        {
            return false;
        }

        phase = State::Rejected;
        customResolved = false;
        customPush = nullptr;
        error = std::move(rejectedError);
        failureRef = failure;
        customFailure = std::move(pushFailure);
        reported = alreadyReported;
    }

    resumeWaitersOnMainLoop();
    return true;
}

Promise::State Promise::state() const
{
    std::lock_guard<std::mutex> lock(mutex);
    return phase;
}

void Promise::breakIfPending()
{
    // Reject a still-pending promise whose only resolver was discarded, mirroring `std::promise` broken-promise semantics so awaiters resume and their coroutine refs are released.
    if (runtime.stopped())
    {
        return;
    }

    // Nothing failed, so a broken promise no one observes is never reported.
    rejectReported("The deferred resolver was discarded before the promise settled.");
}

// Pushes the table that names, for every coroutine, the await it is suspended in, or false once its task was cancelled, with weak keys so a finished coroutine leaves it.
void Promise::pushAwaits(lua_State* L)
{
    if (lua_getfield(L, LUA_REGISTRYINDEX, AwaitsKey) == LUA_TTABLE)
    {
        return;
    }

    lua_pop(L, 1);
    lua_newtable(L);
    lua_createtable(L, 0, 1);
    lua_pushliteral(L, "k");
    lua_setfield(L, -2, "__mode");
    lua_setmetatable(L, -2);
    lua_pushvalue(L, -1);
    lua_setfield(L, LUA_REGISTRYINDEX, AwaitsKey);
}

bool Promise::cancelled(lua_State* L)
{
    pushAwaits(L);
    lua_pushthread(L);
    lua_rawget(L, -2);
    const bool stopped = lua_isboolean(L, -1) && !lua_toboolean(L, -1);
    lua_pop(L, 2);
    return stopped;
}

// Names the await the running coroutine is about to be suspended in, so only a promise it still waits for resumes it.
lua_Integer Promise::beginAwait(lua_State* L)
{
    lua_getfield(L, LUA_REGISTRYINDEX, AwaitCountKey);
    const lua_Integer token = lua_tointeger(L, -1) + 1;
    lua_pop(L, 1);
    lua_pushinteger(L, token);
    lua_setfield(L, LUA_REGISTRYINDEX, AwaitCountKey);

    pushAwaits(L);
    lua_pushthread(L);
    lua_pushinteger(L, token);
    lua_rawset(L, -3);
    lua_pop(L, 1);
    return token;
}

// Answers whether the coroutine on top of the stack is still suspended in the await the token names, and takes it out of that await when it is.
bool Promise::claimResume(lua_State* L, lua_Integer token)
{
    lua_State* coroutine = lua_tothread(L, -1);
    if (coroutine == nullptr || lua_status(coroutine) != LUA_YIELD)
    {
        return false;
    }

    pushAwaits(L);
    lua_pushvalue(L, -2);
    lua_rawget(L, -2);
    const bool current = lua_isinteger(L, -1) && lua_tointeger(L, -1) == token;
    lua_pop(L, 1);

    if (current)
    {
        lua_pushvalue(L, -2);
        lua_pushnil(L);
        lua_rawset(L, -3);
    }

    lua_pop(L, 1);
    return current;
}

// A cancelled task is never resumed by what it awaits, and it is closed, which runs its to-be-closed variables, at once when it is suspended and right after its next await when it is the one running.
void Promise::cancelTask(lua_State* L, int threadIndex)
{
    const int thread = lua_absindex(L, threadIndex);
    pushAwaits(L);
    lua_pushvalue(L, thread);
    lua_pushboolean(L, 0);
    lua_rawset(L, -3);
    lua_pop(L, 1);

    lua_State* task = lua_tothread(L, thread);
    if (task != nullptr && lua_status(task) == LUA_YIELD)
    {
        closeTask(L, task);
    }
}

// Closes a suspended task, and hands a failure one of its to-be-closed variables raised to the failure handler of the application.
void Promise::closeTask(lua_State* L, lua_State* task)
{
    if (lua_closethread(task, L) == LUA_OK)
    {
        return;
    }

    // The value a closing variable raised is the failure, a table included, since the stack it was raised on is gone.
    lua_xmove(task, L, 1);
    AsyncModule::describeRaised(L);
    std::ignore = AsyncModule::fail(L);
}

// Closes a cancelled task that reached an await once it has yielded, since a coroutine cannot close itself while it runs.
void Promise::closeAfterYield(lua_State* L)
{
    lua_pushthread(L);
    const int threadRef = luaL_ref(L, LUA_REGISTRYINDEX);
    Runtime* owner = &runtime;

    // clang-format off
    runtime.scheduler().mainLoop().post([owner, threadRef]
    {
        if (owner->stopped())
        {
            return;
        }

        lua_State* mainState = owner->luaState();
        lua_rawgeti(mainState, LUA_REGISTRYINDEX, threadRef);
        lua_State* task = lua_tothread(mainState, -1);
        if (task != nullptr && lua_status(task) == LUA_YIELD)
        {
            closeTask(mainState, task);
        }

        lua_pop(mainState, 1);
        luaL_unref(mainState, LUA_REGISTRYINDEX, threadRef);
    });
    // clang-format on
}

int Promise::prepareAwait(lua_State* L)
{
    // Every await observes the promise, so its rejection is never reported as unhandled.
    {
        std::lock_guard<std::mutex> lock(mutex);
        observed = true;
    }

    // A cancelled task stops at its await, even one that would answer at once, and is closed once it yielded there.
    if (cancelled(L))
    {
        closeAfterYield(L);
        return -1;
    }

    // The outcome changes only on this thread once settled, so it is read in place after the lock and never copied per awaiter.
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (phase == State::Pending)
        {
            lua_pushthread(L);
            waiting.push_back({luaL_ref(L, LUA_REGISTRYINDEX), beginAwait(L)});
            return -1;
        }
    }

    return pushOutcome(L);
}

// Pushes what an await of the settled promise answers and returns how many values that is: the value, or `nil` with the message and, when there is one, the table of the failure.
int Promise::pushOutcome(lua_State* L)
{
    if (state() == State::Resolved && pushResolved(L))
    {
        return 1;
    }

    lua_pushnil(L);
    lua_pushlstring(L, error.data(), error.size());
    return pushFailure(L) ? 3 : 2;
}

// Runs a function of native code that pushes one value and answers true, or leaves the error it failed with on the stack and answers false, so a function that throws never takes the coroutines that wait down with it.
bool Promise::callPush(lua_State* L, const PushFunction& push)
{
    lua_pushcfunction(L, &Promise::luaCallPush);
    lua_pushlightuserdata(L, const_cast<PushFunction*>(&push));
    return lua_pcall(L, 1, 1, 0) == LUA_OK;
}

int Promise::luaCallPush(lua_State* L)
{
    const auto& push = *static_cast<const PushFunction*>(lua_touserdata(L, 1));
    lua_settop(L, 0);

    // The error is raised after the handler ended, since raising inside it would leave the exception live while Lua unwinds.
    bool failed = false;
    try
    {
        push(L);
    }
    catch (const std::exception& ex)
    {
        failed = true;
        lua_pushstring(L, ex.what());
    }

    if (failed)
    {
        return lua_error(L);
    }

    return 1;
}

// Pushes the table of the failure, which a custom rejection builds once on the thread that runs Lua, and answers false for a rejection with a message alone.
bool Promise::pushFailure(lua_State* L)
{
    if (failureRef == LUA_NOREF && customFailure)
    {
        const auto push = std::exchange(customFailure, nullptr);
        if (!callPush(L, push))
        {
            lua_pop(L, 1);
            return false;
        }

        failureRef = luaL_ref(L, LUA_REGISTRYINDEX);
    }

    if (failureRef == LUA_NOREF)
    {
        return false;
    }

    lua_rawgeti(L, LUA_REGISTRYINDEX, failureRef);
    return true;
}

// Pushes the resolved value and answers true. Every awaiter shares it: a long string becomes one Lua string the first time and a custom value is pushed by its function, whose failure turns the promise into a rejection.
bool Promise::pushResolved(lua_State* L)
{
    if (customResolved)
    {
        if (callPush(L, customPush))
        {
            return true;
        }

        refuseResolved(L);
        return false;
    }

    if (valueRef != LUA_NOREF)
    {
        lua_rawgeti(L, LUA_REGISTRYINDEX, valueRef);
        return true;
    }

    lua_pushlstring(L, value.data(), value.size());

    // Lua interns a short string by itself, so only a long one is kept for the awaiters to come, and the native copy goes once Lua holds it.
    if (value.size() > kSharedStringBytes)
    {
        lua_pushvalue(L, -1);
        valueRef = luaL_ref(L, LUA_REGISTRYINDEX);
        value = std::string();
    }

    return true;
}

// Rejects a promise whose value could not be handed to Lua with the error at the top of the stack, which it pops, so this awaiter and the later ones receive that error instead of waiting forever.
void Promise::refuseResolved(lua_State* L)
{
    AsyncModule::describeRaised(L);
    lua_getfield(L, -1, "message");
    std::string message = lua_tostring(L, -1);
    lua_pop(L, 1);
    failureRef = luaL_ref(L, LUA_REGISTRYINDEX);

    std::lock_guard<std::mutex> lock(mutex);
    phase = State::Rejected;
    customResolved = false;
    customPush = nullptr;
    error = std::move(message);
}

void Promise::runPendingResumes()
{
    // Skips the resume when the runtime is stopped and the Lua state is gone.
    if (runtime.stopped())
    {
        return;
    }

    lua_State* mainState = runtime.luaState();
    if (claimUnobservedRejection())
    {
        reportRejection(mainState);
        return;
    }

    std::vector<Waiter> waiters;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (waiting.empty())
        {
            return;
        }

        waiters.swap(waiting);
    }

    for (const Waiter& waiter : waiters)
    {
        const int ref = waiter.threadRef;
        lua_rawgeti(mainState, LUA_REGISTRYINDEX, ref);
        lua_State* coroutine = lua_tothread(mainState, -1);

        // A coroutine that left this await since, or whose task was cancelled, is not resumed with an answer it no longer waits for.
        const bool resumable = claimResume(mainState, waiter.token);
        lua_pop(mainState, 1);
        if (!resumable)
        {
            luaL_unref(mainState, LUA_REGISTRYINDEX, ref);
            continue;
        }

        // The answer is pushed on the main state, where a push that fails is caught, which the suspended coroutine cannot do.
        const int argCount = pushOutcome(mainState);
        lua_xmove(mainState, coroutine, argCount);

        int nres = 0;
        const int status = lua_resume(coroutine, mainState, argCount, &nres);
        if (status != LUA_OK && status != LUA_YIELD)
        {
            // A plain coroutine that awaited has no caller left to receive its failure, so the failure handler receives it with the traceback of the coroutine, whose stack its failure kept.
            lua_xmove(coroutine, mainState, 1);
            AsyncModule::describeRaised(mainState);
            luaL_traceback(mainState, coroutine, nullptr, 0);
            lua_setfield(mainState, -2, "traceback");
            AsyncModule::report(mainState);
        }

        luaL_unref(mainState, LUA_REGISTRYINDEX, ref);
    }
}

// Answers whether the promise rejected with no one observing it and no report made yet, and claims the report when it did.
bool Promise::claimUnobservedRejection()
{
    std::lock_guard<std::mutex> lock(mutex);
    if (phase != State::Rejected || observed || reported)
    {
        return false;
    }

    reported = true;
    return true;
}

// Hands an unobserved rejection to the failure handler as a rejection, with the error as raised, the traceback and the frames of a failed task, or with the message alone when native code rejected it.
void Promise::reportRejection(lua_State* L)
{
    if (!pushFailure(L))
    {
        lua_createtable(L, 0, 2);
        std::string message;
        {
            std::lock_guard<std::mutex> lock(mutex);
            message = error;
        }

        lua_pushlstring(L, message.data(), message.size());
        lua_setfield(L, -2, "message");
    }

    lua_pushliteral(L, "rejection");
    lua_setfield(L, -2, "kind");
    std::ignore = AsyncModule::fail(L);
}

// Posts the resume of the coroutines that wait on the promise, and posts nothing when none waits and no unobserved rejection is left to report, since an await that comes later reads the settled promise in place.
void Promise::resumeWaitersOnMainLoop()
{
    {
        std::lock_guard<std::mutex> lock(mutex);
        const bool unobservedRejection = phase == State::Rejected && !observed && !reported;
        if (waiting.empty() && !unobservedRejection)
        {
            return;
        }
    }

    auto self = shared_from_this();
    runtime.scheduler().mainLoop().post([self]
                                        { self->runPendingResumes(); });
}

Promise* Promise::check(lua_State* L, int index)
{
    auto* userdata = static_cast<PromiseUserdata*>(luaL_checkudata(L, index, PromiseMeta));
    return userdata->promise.get();
}

void Promise::push(lua_State* L, std::shared_ptr<Promise> promise)
{
    void* memory = lua_newuserdatauv(L, sizeof(PromiseUserdata), 0);
    new (memory) PromiseUserdata{std::move(promise)};

    luaL_getmetatable(L, PromiseMeta);
    lua_setmetatable(L, -2);
}

void Promise::pushMethods(lua_State* L)
{
    installMetatable(L);
    luaL_getmetatable(L, PromiseMeta);
    lua_getfield(L, -1, "__index");
    lua_remove(L, -2);
}

void Promise::installMetatable(lua_State* L)
{
    if (luaL_newmetatable(L, PromiseMeta) == 0)
    {
        lua_pop(L, 1);
        return;
    }

    lua_pushcfunction(L, &Promise::luaGc);
    lua_setfield(L, -2, "__gc");

    lua_newtable(L);

    lua_pushcfunction(L, &Promise::luaAwait);
    lua_setfield(L, -2, "await");

    lua_pushcfunction(L, &Promise::luaIsDone);
    lua_setfield(L, -2, "isDone");

    lua_setfield(L, -2, "__index");
    lua_pop(L, 1);
}

} // namespace varn::async
