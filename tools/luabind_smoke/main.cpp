// Smoke test for the luabind port against the configured VM (LuaJIT 2.1, or Lua 5.1.5 compiled as C++ with ANOMALY_LUA=lua51):
// binds a class, a property and free functions, calls them from Lua and from C++, and checks how errors and C++ exceptions
// travel across the boundary.
//
// What "error" and "exception" mean depends on how luabind was built (see src/3rd party/luabind/CMakeLists.txt):
//  - LUABIND_NO_EXCEPTIONS (the release engine's mode, our default): luabind never throws or catches; a failed
//    call_function() goes to luabind::set_error_callback(). C++ exceptions thrown by bound functions are not
//    caught by luabind, so they cross the Lua frames natively (LuaJIT's unwinder; Lua 5.1's catch(...) in lua_pcall, which
//    reports them as the error "C++ exception").
//  - otherwise (the debug engine's mode): luabind::error / cast_failed are thrown and bound functions' exceptions
//    are converted into Lua errors.
// Both modes must pass; the test reports which one it ran in.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

#include <sys/wait.h>
#include <unistd.h>

#include <luabind/luabind.hpp>

namespace
{
int g_failures = 0;

// The state Counter::fail raises its Lua error in (set by test_error_survive).
lua_State* g_fail_L = nullptr;

#define CHECK(cond)                                                                                              \
    do                                                                                                           \
    {                                                                                                            \
        if (!(cond))                                                                                             \
        {                                                                                                        \
            std::printf("  FAIL line %d: %s\n", __LINE__, #cond);                                               \
            ++g_failures;                                                                                        \
        }                                                                                                        \
    } while (0)

// ---- the bound C++ side ---------------------------------------------------------------------------------

struct Counter
{
    explicit Counter(int v) : value(v) { ++live; }
    Counter(const Counter& o) : value(o.value), scale(o.scale) { ++live; }
    virtual ~Counter() { --live; }

    void add(int n) { value += n; }
    int get() const { return value; }
    void set_value(int v) { value = v; }
    [[noreturn]] void explode() const { throw std::runtime_error("counter exploded"); }
    // Raises a Lua error (not a C++ exception) from a bound method: the error-survive test calls it
    // through call_member (detail/call_member.hpp). The state is the one the test set g_fail_L to.
    void fail() const { luaL_error(g_fail_L, "member kaboom"); }

    int value;
    float scale = 1.5f;
    static int live;
};
int Counter::live = 0;

struct Derived : Counter
{
    Derived() : Counter(100) {}
    int twice() const { return value * 2; }
};

int free_add(int a, int b) { return a + b; }

const char* greet(const char* name)
{
    static std::string buffer;
    buffer = std::string("Hello, ") + name;
    return buffer.c_str();
}

[[noreturn]] void free_throw() { throw std::runtime_error("free function exploded"); }

void register_bindings(lua_State* L)
{
    using namespace luabind;
    open(L);
    module(L)
    [
        def("free_add", &free_add),
        def("greet", &greet),
        def("free_throw", &free_throw),

        class_<Counter>("Counter")
            .def(constructor<int>())
            .def("add", &Counter::add)
            .def("get", &Counter::get)
            .def("explode", &Counter::explode)
            .def("fail", &Counter::fail)
            .property("value", &Counter::get, &Counter::set_value)
            .def_readwrite("scale", &Counter::scale),

        class_<Derived, Counter>("Derived")
            .def(constructor<>())
            .def("twice", &Derived::twice)
    ];
}

// A Lua error raised under a C++ frame with a destructor: the destructor must run (LuaJIT unwinds with the system unwinder on
// arm64, Lua 5.1 compiled as C++ throws a C++ exception; a longjmp would skip it).
int g_guards_live = 0;
struct Guard
{
    Guard() { ++g_guards_live; }
    ~Guard() { --g_guards_live; }
};
int raise_under_guard(lua_State* L)
{
    Guard g;
    return luaL_error(L, "raised under a guard");
}

// ---- helpers -------------------------------------------------------------------------------------------

// Runs a chunk under lua_pcall. Returns true on success; otherwise copies the error message into 'error'.
bool run(lua_State* L, const char* code, std::string* error = nullptr)
{
    int status = luaL_loadstring(L, code);
    if (status == 0)
        status = lua_pcall(L, 0, 0, 0);
    if (status != 0)
    {
        if (error)
            *error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(non-string error)";
        lua_pop(L, 1);
        return false;
    }
    return true;
}

lua_State* new_state()
{
    lua_State* L = luaL_newstate();
    luaL_openlibs(L);
    register_bindings(L);
    return L;
}

bool contains(const std::string& s, const char* needle) { return s.find(needle) != std::string::npos; }

// ---- tests ---------------------------------------------------------------------------------------------

void test_bindings()
{
    std::printf("bindings: class, method, property, inheritance, free functions\n");
    lua_State* L = new_state();

    std::string err;
    const bool ok = run(L, R"lua(
        local c = Counter(5)
        c:add(3)
        assert(c:get() == 8, "method")
        c.value = 20
        assert(c.value == 20 and c:get() == 20, "property")
        c.scale = 2.5
        assert(c.scale == 2.5, "readwrite member")
        assert(free_add(2, 3) == 5, "free function")
        assert(greet("Zone") == "Hello, Zone", "string argument and result")

        local d = Derived()
        d:add(1)
        assert(d:get() == 101 and d:twice() == 202, "inherited method")
        result = c:get() + free_add(40, 2)
    )lua", &err);
    if (!ok)
        std::printf("  script error: %s\n", err.c_str());
    CHECK(ok);

    lua_getglobal(L, "result");
    CHECK(lua_tointeger(L, -1) == 62);
    lua_pop(L, 1);

    // A Lua error must come back through lua_pcall with its message intact.
    CHECK(!run(L, "error('boom from lua')", &err) && contains(err, "boom from lua"));
    CHECK(!run(L, "local t = nil; return t.x", &err) && contains(err, "index"));
    CHECK(!run(L, "Counter(1):no_such_method()", &err));
    std::printf("  lua error message: %s\n", err.c_str());

    lua_close(L);
    CHECK(Counter::live == 0);
}

void test_call_from_cpp()
{
    std::printf("call_function: C++ -> Lua with values and a C++ object\n");
    lua_State* L = new_state();
    CHECK(run(L, "function lua_mul(a, b) return a * b end\n"
                 "function touch(c) c:add(10) return c:get() end"));

    CHECK(luabind::call_function<int>(L, "lua_mul", 6, 7) == 42);

    Counter native(1);
    CHECK(luabind::call_function<int>(L, "touch", &native) == 11);
    CHECK(native.get() == 11); // the Lua side mutated the C++ object, not a copy

    lua_close(L);
    CHECK(Counter::live == 1); // only 'native' is left
}

void test_gc()
{
    std::printf("garbage collection destroys bound C++ objects\n");
    CHECK(Counter::live == 0);
    lua_State* L = new_state();
    CHECK(run(L, "do local c = Counter(1); local d = Derived() end collectgarbage() collectgarbage()"));
    CHECK(Counter::live == 0);
    CHECK(run(L, "keep = Counter(7)"));
    CHECK(Counter::live == 1);
    lua_close(L); // lua_close runs the remaining finalizers
    CHECK(Counter::live == 0);
}

void test_cpp_exceptions_in_bound_functions()
{
    std::printf("a C++ exception thrown by a bound function\n");
    lua_State* L = new_state();
    std::string err;
    bool propagated = false;
    bool ok = true;
    try
    {
        ok = run(L, "free_throw()", &err);
    }
    catch (const std::exception& e)
    {
        propagated = true;
        err = e.what();
    }

#ifdef LUABIND_NO_EXCEPTIONS
    // luabind does not catch: either LuaJIT's unwinder hands it to C++ or lua_pcall reports it. Never a crash.
    std::printf("  (no-exceptions build) %s: \"%s\"\n",
                propagated ? "propagated through the Lua frames to the C++ catch" : "caught by lua_pcall", err.c_str());
    CHECK(propagated || !ok);
    // Do not close this state if the exception skipped lua_pcall's cleanup.
    if (!propagated)
        lua_close(L);
#else
    std::printf("  (exceptions build) lua_pcall reported: \"%s\"\n", err.c_str());
    CHECK(!propagated && !ok && contains(err, "free function exploded"));
    CHECK(!run(L, "Counter(3):explode()", &err) && contains(err, "counter exploded"));
    lua_close(L);
#endif
}

void test_lua_error_unwinds_cpp_frames()
{
    std::printf("a Lua error unwinds C++ frames (destructors run)\n");
    lua_State* L = luaL_newstate();
    luaL_openlibs(L);
    lua_register(L, "raise_under_guard", raise_under_guard);
    std::string err;
    CHECK(!run(L, "raise_under_guard()", &err) && contains(err, "raised under a guard"));
    CHECK(g_guards_live == 0);
    // and the state is still usable
    CHECK(run(L, "assert(select(2, pcall(raise_under_guard)):find('guard'))"));
    CHECK(g_guards_live == 0);
    lua_close(L);
}

void test_argument_conversion()
{
    std::printf("argument conversion (luabind has no error checking in this build)\n");
    lua_State* L = new_state();
    // Arguments are converted by lua_tonumber/lua_tostring without checks: numeric strings work.
    CHECK(run(L, "assert(free_add('7', 1) == 8)"));
    lua_close(L);
}

#ifdef LUABIND_NO_EXCEPTIONS
int g_error_pipe = -1;

void on_lua_error(lua_State* L)
{
    const char* msg = lua_tostring(L, -1);
    if (!msg)
        msg = "(no message)";
    const ssize_t n = write(g_error_pipe, msg, std::strlen(msg));
    (void)n;
    _exit(42); // like the engine's callback (Debug.fatal) this never returns to luabind
}
#endif

void test_call_function_failure()
{
    std::printf("call_function on a Lua function that errors\n");
    lua_State* L = new_state();
    // A non-void call: the void variant reports from a noexcept destructor, which cannot throw (it would
    // terminate in exceptions mode), so errors in void calls are only observable through the callback.
    CHECK(run(L, "function kaboom() error('lua kaboom') return 1 end"));

#ifdef LUABIND_NO_EXCEPTIONS
    // luabind hands the failure to the error callback and then carries on regardless, so the callback has to
    // leave. Run it in a child process to observe that.
    int fds[2];
    CHECK(pipe(fds) == 0);
    const pid_t pid = fork();
    if (pid == 0)
    {
        close(fds[0]);
        g_error_pipe = fds[1];
        luabind::set_error_callback(&on_lua_error);
        (void)static_cast<int>(luabind::call_function<int>(L, "kaboom"));
        _exit(0); // not reached if the callback ran
    }
    close(fds[1]);
    char buf[256] = {};
    const ssize_t n = read(fds[0], buf, sizeof(buf) - 1);
    close(fds[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    std::printf("  error callback received: \"%s\" (child status: exited=%d code=%d signalled=%d sig=%d)\n",
                n > 0 ? buf : "", WIFEXITED(status), WIFEXITED(status) ? WEXITSTATUS(status) : -1,
                WIFSIGNALED(status), WIFSIGNALED(status) ? WTERMSIG(status) : -1);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 42);
    CHECK(contains(buf, "lua kaboom"));
#else
    bool caught = false;
    try
    {
        (void)static_cast<int>(luabind::call_function<int>(L, "kaboom"));
    }
    catch (const luabind::error& e)
    {
        caught = true;
        const char* msg = lua_tostring(e.state(), -1);
        std::printf("  luabind::error: \"%s\"\n", msg ? msg : "");
        CHECK(msg && contains(msg, "lua kaboom"));
    }
    CHECK(caught);
#endif
    lua_close(L);
}

#ifdef LUABIND_NO_EXCEPTIONS
// ---- the error-survive mechanism (Anomaly Coop, review #8) ----------------------------------------------
// Inside a co-op session the engine sets luabind::set_error_survive_callback(): a failed pcall is
// logged and the call proxies return safe_result instead of reaching the error callback (which in
// the engine is Debug.fatal and never returns). Outside a session the callback answers false and
// the stock path takes over, exactly as before the survive mechanism existed.
bool g_survive_active = false;
int g_survived = 0;

bool survive_error(lua_State* L)
{
    ++g_survived;
    const char* msg = lua_tostring(L, -1);
    std::printf("  survive callback: \"%s\"\n", msg ? msg : "(no message)");
    return g_survive_active;
}

void test_error_survive()
{
    std::printf("error survive: safe_result inside a session, stock path outside\n");
    lua_State* L = new_state();
    {
        g_fail_L = L;
        CHECK(run(L, "function kaboom() error('lua kaboom') return 1 end\n"
                     "gcounter = Counter(1)\n"));

        // ---- inside a session: every call proxy survives the error -------------------------------
        luabind::set_error_survive_callback(&survive_error);
        g_survive_active = true;
        const int top = lua_gettop(L);

        // typed call (detail/call_function.hpp): safe_result<int>, the stack left clean
        CHECK(luabind::call_function<int>(L, "kaboom") == 0);
        CHECK(lua_gettop(L) == top);

        // the no-result call drops the error itself and keeps going
        luabind::call_function<void>(L, "kaboom");
        CHECK(lua_gettop(L) == top);

        // safe_result<object> (object.hpp): a luabind::object holding nil, as if the function returned nil
        luabind::object nil_obj = luabind::call_function<luabind::object>(L, "kaboom");
        CHECK(nil_obj.type() == LUA_TNIL);
        CHECK(lua_gettop(L) == top);

        // proxy_caller (object.hpp): both the result path and the destructor path
        luabind::object kaboom_fn = luabind::get_globals(L)["kaboom"];
        luabind::object proxy_result = kaboom_fn();
        CHECK(proxy_result.type() == LUA_TNIL);
        CHECK(lua_gettop(L) == top);
        kaboom_fn(); // prvalue: destroyed without a conversion
        CHECK(lua_gettop(L) == top);

        // functor proxies (functor.hpp): typed result
        luabind::functor<int> f(L, "kaboom");
        CHECK(static_cast<int>(f()) == 0);
        CHECK(lua_gettop(L) == top);

        // call_member (detail/call_member.hpp): a bound method raising a Lua error, void and typed
        luabind::object counter = luabind::get_globals(L)["gcounter"];
        luabind::call_member<void>(counter, "fail");
        CHECK(lua_gettop(L) == top);
        CHECK(static_cast<int>(luabind::call_member<int>(counter, "fail")) == 0);
        CHECK(lua_gettop(L) == top);

        // a value that is no C++ object where one is expected: the converter makes it a Lua error
        // (raylink_not_a_cpp_object, detail/policy.hpp), survived like any other one
        luabind::set_not_object_is_error([] { return g_survive_active; });
        CHECK(luabind::call_function<int>(L, "touch", 42) == 0); // 'touch' takes a Counter*
        luabind::set_not_object_is_error(nullptr);
        CHECK(lua_gettop(L) == top);

        CHECK(g_survived >= 9);
        CHECK(Counter::live == 1); // the instance is intact, nothing was destroyed half-way

        // ---- outside a session: the stock path -----------------------------------------------------
        // The survive callback answers false: the error callback must run (in the engine it is
        // Debug.fatal and never returns). Observed in a child process, like test_call_function_failure.
        g_survive_active = false;
        int fds[2];
        CHECK(pipe(fds) == 0);
        const pid_t pid = fork();
        if (pid == 0)
        {
            close(fds[0]);
            g_error_pipe = fds[1];
            luabind::set_error_survive_callback(&survive_error);
            luabind::set_error_callback(&on_lua_error);
            (void)static_cast<int>(luabind::call_function<int>(L, "kaboom"));
            _exit(0); // not reached if the stock error callback ran
        }
        close(fds[1]);
        char buf[256] = {};
        const ssize_t n = read(fds[0], buf, sizeof(buf) - 1);
        close(fds[0]);
        int status = 0;
        waitpid(pid, &status, 0);
        std::printf("  stock path (callback answered false) received: \"%s\"\n", n > 0 ? buf : "");
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 42);
        CHECK(contains(buf, "lua kaboom"));
        // (the survive callback was asked first in the child: pcall_error_survived asks it before the
        // error callback - the child's own copy of g_survived proves nothing here, its exit status does)

        luabind::set_error_survive_callback(nullptr);
        g_fail_L = nullptr;
    }
    // The proxies above hold lua_references into L: they are gone before the state closes.
    lua_close(L);
}
#endif // LUABIND_NO_EXCEPTIONS

void test_allocator_hook()
{
    std::printf("luabind::set_allocator is honoured\n");
    static size_t calls = 0;
    static auto counting = [](const void* ptr, size_t size) -> void*
    {
        ++calls;
        if (!size)
        {
            std::free(const_cast<void*>(ptr));
            return nullptr;
        }
        return ptr ? std::realloc(const_cast<void*>(ptr), size) : std::malloc(size);
    };
    luabind::set_allocator(+[](const void* ptr, size_t size) -> void* { return counting(ptr, size); });

    lua_State* L = new_state();
    CHECK(run(L, "local c = Counter(1); c:add(1)"));
    lua_close(L);
    std::printf("  allocator calls: %zu\n", calls);
    CHECK(calls > 0);

    luabind::set_allocator(nullptr); // back to malloc/realloc/free
}

void report_lua()
{
    lua_State* L = luaL_newstate();
    luaL_openlibs(L);
    run(L, "local ok, jit = pcall(require, 'jit');"
           "io.write('  ', _VERSION, ', ', ok and jit.version or 'no jit module', ', jit ',"
           "         (ok and jit.status()) and 'on' or 'off', ', ', ok and jit.arch or '?', '\\n')");
    lua_close(L);
}
} // namespace

int main()
{
    std::printf("luabind_smoke (%s)\n",
#ifdef LUABIND_NO_EXCEPTIONS
                "LUABIND_NO_EXCEPTIONS"
#else
                "exceptions enabled"
#endif
    );
    report_lua();

    test_bindings();
    test_call_from_cpp();
    test_gc();
    test_argument_conversion();
    test_lua_error_unwinds_cpp_frames();
    test_call_function_failure();
#ifdef LUABIND_NO_EXCEPTIONS
    test_error_survive(); // before the allocator test: it counts allocator calls from a fresh state
#endif
    test_allocator_hook();
    test_cpp_exceptions_in_bound_functions(); // last: the no-exceptions variant may leave a state unusable

    std::printf(g_failures ? "luabind_smoke: FAILED (%d)\n" : "luabind_smoke: passed\n", g_failures);
    return g_failures ? 1 : 0;
}
