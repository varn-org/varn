#pragma once

#include <memory>

struct lua_State;

namespace varn::runtime
{
class Runtime;
}

namespace varn::http::client
{
class HttpClient;
class HttpClientInterceptor;
}

namespace varn::http
{

class HttpClientModule
{
public:
    HttpClientModule() = delete;

    static void registerClient(lua_State* L);
    static void setInterceptor(lua_State* L, std::shared_ptr<client::HttpClientInterceptor> interceptor);

private:
    static int luaClientRequest(lua_State* L);
    static int luaClientStream(lua_State* L);
    static int luaClientDownload(lua_State* L);
    static int luaClientOpen(lua_State* L);
    static int luaClientGc(lua_State* L);
    static void installPrelude(lua_State* L);
    static varn::runtime::Runtime& luaRuntime(lua_State* L);
    static client::HttpClient* findClient(lua_State* L);
    static client::HttpClient& makeClient(lua_State* L, std::shared_ptr<client::HttpClientInterceptor> interceptor);
    static client::HttpClient& luaClient(lua_State* L);
};

} // namespace varn::http
