#include "bq/script/ScriptHost.h"

#include "bq/core/Log.h"
#include "bq/vfs/FileWatcher.h"
#include "bq/vfs/Vfs.h"

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <sol/sol.hpp>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace bq::script
{

struct ScriptHost::Impl
{
    size_t memUsed = 0;
    size_t memLimit = 0;
    i64 budget = 0;
    i64 budgetLeft = 0;
    std::unique_ptr<sol::state> lua;

    struct Script
    {
        sol::environment env;
        sol::object module;
    };
    std::map<std::string, Script> scripts;
    struct Handler
    {
        std::string owner, event;
        sol::protected_function fn;
    };
    std::vector<Handler> handlers;
    std::map<std::string, sol::object> modules; // bq.require cache
    std::string current;                        // script being loaded (owner of new handlers)
    ScriptStats stats;
    u64 rng = 0x9E3779B97F4A7C15ull; // splitmix64 state for bq.random (deterministic per seed)

    double nextRandom()
    {
        u64 z = (rng += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        z ^= z >> 31;
        return static_cast<double>(z >> 11) * (1.0 / 9007199254740992.0);
    }

    static void* alloc(void* ud, void* ptr, size_t osize, size_t nsize)
    {
        auto* self = static_cast<Impl*>(ud);
        if (!ptr) osize = 0; // osize carries a type tag for new blocks
        if (nsize == 0)
        {
            self->memUsed -= osize;
            std::free(ptr);
            return nullptr;
        }
        if (nsize > osize && self->memUsed - osize + nsize > self->memLimit) return nullptr; // Lua raises "not enough memory"
        void* p = std::realloc(ptr, nsize);
        if (p) self->memUsed = self->memUsed - osize + nsize;
        return p;
    }

    static void countHook(lua_State* L, lua_Debug*)
    {
        Impl* self = *static_cast<Impl**>(lua_getextraspace(L));
        self->budgetLeft -= 1000;
        if (self->budgetLeft <= 0)
        {
            ++self->stats.instructionAborts;
            luaL_error(L, "instruction limit exceeded (%d per call)", static_cast<int>(self->budget));
        }
    }

    template <class... Args>
    sol::protected_function_result call(const sol::protected_function& fn, Args&&... args)
    {
        budgetLeft = budget;
        ++stats.calls;
        auto r = fn(std::forward<Args>(args)...);
        if (!r.valid())
        {
            sol::error e = r;
            ++stats.errors;
            stats.lastError = e.what();
            BQ_LOG_WARN("lua", "{}", stats.lastError);
        }
        return r;
    }
};

namespace
{

sol::table toTable(sol::state& lua, const ScriptTable& t)
{
    sol::table out = lua.create_table();
    for (const auto& [k, v] : t)
    {
        if (const double* d = std::get_if<double>(&v); d && std::floor(*d) == *d && std::abs(*d) < 9.0e15)
            out[k] = static_cast<long long>(*d); // whole numbers are Lua integers ("2", not "2.0")
        else
            std::visit([&](const auto& x)
            { out[k] = x; }, v);
    }
    return out;
}

void readBack(const sol::table& t, ScriptTable& out)
{
    for (const auto& [key, value] : t)
    {
        if (key.get_type() != sol::type::string) continue;
        const std::string k = key.as<std::string>();
        switch (value.get_type())
        {
            case sol::type::number: out[k] = value.as<double>(); break;
            case sol::type::string: out[k] = value.as<std::string>(); break;
            case sol::type::boolean: out[k] = value.as<bool>(); break;
            default: break;
        }
    }
}

} // namespace

ScriptHost::ScriptHost(const vfs::Vfs& vfs, ScriptLimits limits) : m_impl(std::make_unique<Impl>()), m_vfs(vfs)
{
    Impl& im = *m_impl;
    im.memLimit = limits.memoryBytes;
    im.budget = static_cast<i64>(limits.instructionsPerCall);
    im.lua = std::make_unique<sol::state>(sol::default_at_panic, &Impl::alloc, &im);
    sol::state& lua = *im.lua;
    *static_cast<Impl**>(lua_getextraspace(lua.lua_state())) = &im;
    lua_sethook(lua.lua_state(), &Impl::countHook, LUA_MASKCOUNT, 1000);

    lua.open_libraries(sol::lib::base, sol::lib::string, sol::lib::table, sol::lib::math, sol::lib::utf8, sol::lib::coroutine);
    lua["dofile"] = sol::nil;
    lua["loadfile"] = sol::nil;
    lua.safe_script(R"(
        local rawload = load
        load = function(chunk, name, _mode, env) return rawload(chunk, name, "t", env) end
    )",
        "@bq_sandbox");

    sol::table bq = lua.create_named_table("bq");
    bq.set_function("log", [](const std::string& msg)
    {
        BQ_LOG_INFO("lua", "{}", msg);
    });
    bq["version"] = "stage3";
    // bq.random() -> [0, 1); bq.random(n) -> integer 1..n. Seeded by the host, never by scripts.
    bq.set_function("random", [this](sol::optional<long long> n) -> sol::object
    {
        const double r = m_impl->nextRandom();
        if (n && *n >= 1) return sol::make_object(*m_impl->lua, static_cast<long long>(r * static_cast<double>(*n)) + 1);
        return sol::make_object(*m_impl->lua, r);
    });
    sol::table events = lua.create_table();
    bq["events"] = events;
    events.set_function("on", [this](const std::string& name, sol::protected_function fn, sol::this_state s)
    {
        if (!m_knownEvents.empty() && std::find(m_knownEvents.begin(), m_knownEvents.end(), name) == m_knownEvents.end())
        {
            (void)s;
            throw sol::error("unknown event '" + name + "'");
        }
        m_impl->handlers.push_back({m_impl->current.empty() ? std::string("<chunk>") : m_impl->current, name, fn});
    });
    bq.set_function("require", [this](const std::string& path, sol::this_state s) -> sol::object
    {
        sol::state_view L(s);
        if (!path.starts_with("scripts/") || path.find("..") != std::string::npos)
        {
            throw sol::error("bq.require: '" + path + "' must be a path under scripts/");
        }
        const std::string vpath = "assets:/" + path + ".lua";
        if (auto it = m_impl->modules.find(vpath); it != m_impl->modules.end()) return it->second;
        auto text = m_vfs.readText(vpath);
        if (!text) throw sol::error("bq.require: " + vpath + " not found");
        sol::load_result chunk = L.load(*text, "@" + vpath, sol::load_mode::text);
        if (!chunk.valid())
        {
            sol::error e = chunk;
            throw e;
        }
        sol::protected_function f = chunk;
        sol::environment env(L, sol::create, L.globals());
        sol::set_environment(env, f);
        auto r = f();
        if (!r.valid())
        {
            sol::error e = r;
            throw e;
        }
        sol::object module = r.get_type() == sol::type::none ? sol::object(sol::nil) : r.get<sol::object>();
        m_impl->modules[vpath] = module;
        return module;
    });
}

ScriptHost::~ScriptHost()
{
    // Drop references before the state goes away.
    m_impl->handlers.clear();
    m_impl->scripts.clear();
    m_impl->modules.clear();
    m_impl->lua.reset();
}

sol::state& ScriptHost::lua() { return *m_impl->lua; }
void ScriptHost::setRandomSeed(u64 seed) { m_impl->rng = seed; }

const ScriptStats& ScriptHost::stats() const
{
    m_impl->stats.memoryBytes = m_impl->memUsed;
    return m_impl->stats;
}

bool ScriptHost::isLoaded(const std::string& path) const { return m_impl->scripts.contains(path); }

void ScriptHost::unloadScript(const std::string& path)
{
    auto& h = m_impl->handlers;
    h.erase(std::remove_if(h.begin(), h.end(), [&](const Impl::Handler& x)
    { return x.owner == path; }),
        h.end());
    m_impl->scripts.erase(path);
    // Only this file's own module, if something required it. Clearing them all would give scripts
    // loaded after this one fresh copies of shared modules (scripts/lib), with state apart from
    // the copies earlier scripts hold. A change under scripts/lib reloads everything (pollHotReload).
    m_impl->modules.erase(path);
}

void ScriptHost::forgetModules() { m_impl->modules.clear(); }

bool ScriptHost::loadScript(const std::string& path)
{
    Impl& im = *m_impl;
    unloadScript(path);
    auto text = m_vfs.readText(path);
    if (!text)
    {
        im.stats.lastError = "script not found: " + path;
        ++im.stats.errors;
        BQ_LOG_WARN("lua", "{}", im.stats.lastError);
        return false;
    }
    sol::state& lua = *im.lua;
    sol::load_result chunk = lua.load(*text, "@" + path, sol::load_mode::text);
    if (!chunk.valid())
    {
        sol::error e = chunk;
        im.stats.lastError = e.what();
        ++im.stats.errors;
        BQ_LOG_WARN("lua", "{}", im.stats.lastError);
        return false;
    }
    sol::protected_function f = chunk;
    Impl::Script script{sol::environment(lua, sol::create, lua.globals()), sol::nil};
    sol::set_environment(script.env, f);
    im.current = path;
    auto r = im.call(f);
    im.current.clear();
    if (!r.valid())
    {
        unloadScript(path); // drop half-registered handlers
        return false;
    }
    if (r.get_type() == sol::type::table) script.module = r.get<sol::object>();
    im.scripts[path] = std::move(script);
    return true;
}

size_t ScriptHost::loadDirectory(std::string_view dir)
{
    size_t ok = 0;
    auto files = m_vfs.list(dir);
    std::sort(files.begin(), files.end());
    for (const auto& f : files)
        if (f.ends_with(".lua") && loadScript(f)) ++ok;
    return ok;
}

void ScriptHost::enableHotReload(const std::string& dir, bool background)
{
    if (!m_watcher) m_watcher = std::make_unique<vfs::FileWatcher>(m_vfs);
    m_watcher->watchDirectory(dir, ".lua");
    if (background) m_watcher->startBackground();
}

size_t ScriptHost::pollHotReload()
{
    if (!m_watcher) return 0;
    size_t n = 0;
    for (const auto& path : m_watcher->poll())
    {
        if (!m_vfs.exists(path))
        {
            unloadScript(path);
            BQ_LOG_INFO("lua", "unloaded {} (deleted)", path);
            continue;
        }
        if (path.find("/scripts/lib/") != std::string::npos)
        { // library changed: reload every script
            m_impl->modules.clear();
            std::vector<std::string> all;
            for (const auto& [p, _] : m_impl->scripts) all.push_back(p);
            for (const auto& p : all) loadScript(p);
            n += all.size();
            continue;
        }
        if (loadScript(path)) BQ_LOG_INFO("lua", "hot-reloaded {}", path);
        ++n;
    }
    m_impl->stats.reloads += n;
    return n;
}

size_t ScriptHost::dispatch(const std::string& event, ScriptTable& payload)
{
    Impl& im = *m_impl;
    sol::table t = toTable(*im.lua, payload);
    size_t n = 0;
    // Copy: a handler may (re)load scripts and change the list.
    const auto handlers = im.handlers;
    for (const auto& h : handlers)
    {
        if (h.event != event) continue;
        im.call(h.fn, t);
        ++n;
    }
    readBack(t, payload);
    return n;
}

size_t ScriptHost::handlerCount(const std::string& event) const
{
    return static_cast<size_t>(std::count_if(m_impl->handlers.begin(), m_impl->handlers.end(),
        [&](const Impl::Handler& h)
    { return h.event == event; }));
}

bool ScriptHost::hasHook(const std::string& scriptPath, const std::string& hook) const
{
    auto it = m_impl->scripts.find(scriptPath);
    if (it == m_impl->scripts.end() || it->second.module.get_type() != sol::type::table) return false;
    return it->second.module.as<sol::table>()[hook].get_type() == sol::type::function;
}

bool ScriptHost::callHook(const std::string& scriptPath, const std::string& hook, const ScriptTable& ctx,
    std::map<std::string, double>& values)
{
    if (!hasHook(scriptPath, hook)) return false;
    Impl& im = *m_impl;
    sol::protected_function fn = im.scripts[scriptPath].module.as<sol::table>()[hook];
    sol::table vt = im.lua->create_table();
    for (const auto& [k, v] : values) vt[k] = v;
    auto r = im.call(fn, toTable(*im.lua, ctx), vt);
    if (!r.valid()) return false;
    for (const auto& [key, value] : vt)
        if (key.get_type() == sol::type::string && value.get_type() == sol::type::number) values[key.as<std::string>()] = value.as<double>();
    return true;
}

std::vector<std::string> ScriptHost::callHookStrings(const std::string& scriptPath, const std::string& hook, const ScriptTable& ctx)
{
    std::vector<std::string> out;
    if (!hasHook(scriptPath, hook)) return out;
    Impl& im = *m_impl;
    sol::protected_function fn = im.scripts[scriptPath].module.as<sol::table>()[hook];
    auto r = im.call(fn, toTable(*im.lua, ctx));
    if (!r.valid()) return out;
    sol::object result = r.get<sol::object>();
    if (result.get_type() == sol::type::string) out.push_back(result.as<std::string>());
    else if (result.get_type() == sol::type::table)
        for (const auto& [k, v] : result.as<sol::table>())
            if (v.get_type() == sol::type::string) out.push_back(v.as<std::string>());
    return out;
}

std::optional<std::string> ScriptHost::runString(std::string_view source, std::string_view chunkName)
{
    Impl& im = *m_impl;
    sol::load_result chunk = im.lua->load(source, std::string(chunkName), sol::load_mode::text);
    if (!chunk.valid())
    {
        sol::error e = chunk;
        return std::string(e.what());
    }
    sol::protected_function f = chunk;
    sol::environment env(*im.lua, sol::create, im.lua->globals());
    sol::set_environment(env, f);
    auto r = im.call(f);
    if (!r.valid())
    {
        sol::error e = r;
        return std::string(e.what());
    }
    return std::nullopt;
}

} // namespace bq::script
