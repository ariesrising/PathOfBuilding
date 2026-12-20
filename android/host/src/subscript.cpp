// Path of Building mobile host: sub scripts (background Lua states on worker threads)
#include "pob_host.h"

#include <condition_variable>
#include <map>
#include <thread>
#include <deque>

namespace {

struct Value {
	int type = LUA_TNIL;
	bool b = false;
	double n = 0;
	std::string s;
};
using Values = std::vector<Value>;

Values Collect(lua_State* L, int start, int end)
{
	Values v;
	for (int i = start; i <= end; i++) {
		Value x;
		x.type = lua_type(L, i);
		switch (x.type) {
		case LUA_TBOOLEAN: x.b = lua_toboolean(L, i) != 0; break;
		case LUA_TNUMBER: x.n = lua_tonumber(L, i); break;
		case LUA_TSTRING: {
			size_t len;
			const char* s = lua_tolstring(L, i, &len);
			x.s.assign(s, len);
			break;
		}
		default: x.type = LUA_TNIL; break;
		}
		v.push_back(std::move(x));
	}
	return v;
}

int Push(lua_State* L, const Values& v)
{
	lua_checkstack(L, (int)v.size() + 1);
	for (auto& x : v) {
		switch (x.type) {
		case LUA_TBOOLEAN: lua_pushboolean(L, x.b); break;
		case LUA_TNUMBER: lua_pushnumber(L, x.n); break;
		case LUA_TSTRING: lua_pushlstring(L, x.s.data(), x.s.size()); break;
		default: lua_pushnil(L); break;
		}
	}
	return (int)v.size();
}

struct Call {
	std::string name;
	Values args;
};

struct SubScript {
	int id = 0;
	lua_State* L = nullptr;
	std::thread thread;
	std::mutex m;
	std::condition_variable cv;
	std::deque<Call> subCalls;     // fire-and-forget calls to the main script
	bool funcWaiting = false;      // blocking call pending
	Call funcCall;
	Values funcResult;
	bool funcDone = false;
	std::atomic<bool> finished{false};
	std::atomic<bool> aborted{false};
	bool failed = false;
	std::string error;
	Values results;
};

std::map<int, std::shared_ptr<SubScript>> gScripts;
int gNextId = 1;

SubScript* SelfOf(lua_State* L)
{
	lua_getfield(L, LUA_REGISTRYINDEX, "pobsubscript");
	SubScript* ss = (SubScript*)lua_touserdata(L, -1);
	lua_pop(L, 1);
	return ss;
}

int l_SubFunc(lua_State* L)
{
	SubScript* ss = SelfOf(L);
	const char* name = lua_tostring(L, lua_upvalueindex(1));
	std::unique_lock<std::mutex> lk(ss->m);
	ss->funcCall.name = name;
	ss->funcCall.args = Collect(L, 1, lua_gettop(L));
	ss->funcDone = false;
	ss->funcWaiting = true;
	ss->cv.wait(lk, [&] { return ss->funcDone || ss->aborted; });
	ss->funcWaiting = false;
	if (ss->aborted) {
		return luaL_error(L, "aborted");
	}
	Values r = std::move(ss->funcResult);
	lk.unlock();
	return Push(L, r);
}

int l_SubSub(lua_State* L)
{
	SubScript* ss = SelfOf(L);
	const char* name = lua_tostring(L, lua_upvalueindex(1));
	Call c;
	c.name = name;
	c.args = Collect(L, 1, lua_gettop(L));
	std::lock_guard<std::mutex> lk(ss->m);
	ss->subCalls.push_back(std::move(c));
	return 0;
}

int l_noop(lua_State* L) { return 0; }

void HookStop(lua_State* L, lua_Debug*)
{
	SubScript* ss = SelfOf(L);
	if (ss && ss->aborted) luaL_error(L, "aborted");
}

void RegisterList(lua_State* L, const char* list, lua_CFunction f)
{
	std::string s = list ? list : "";
	size_t start = 0;
	while (start <= s.size()) {
		size_t end = s.find(',', start);
		if (end == std::string::npos) end = s.size();
		std::string name = s.substr(start, end - start);
		if (!name.empty()) {
			lua_pushstring(L, name.c_str());
			lua_pushcclosure(L, f, 1);
			lua_setglobal(L, name.c_str());
		}
		start = end + 1;
	}
}

int Traceback(lua_State* L)
{
	if (!lua_isstring(L, 1)) return 1;
	lua_getglobal(L, "debug");
	lua_getfield(L, -1, "traceback");
	lua_pushvalue(L, 1);
	lua_pushinteger(L, 2);
	lua_call(L, 2, 1);
	return 1;
}

void ThreadMain(std::shared_ptr<SubScript> ss, int nargs)
{
	lua_State* L = ss->L;
	// stack: traceback, chunk, args...
	int err = lua_pcall(L, nargs, LUA_MULTRET, 1);
	{
		std::lock_guard<std::mutex> lk(ss->m);
		if (err) {
			ss->failed = true;
			const char* m = lua_tostring(L, -1);
			ss->error = m ? m : "unknown error";
		} else {
			ss->results = Collect(L, 2, lua_gettop(L));
		}
	}
	lua_close(L);
	ss->L = nullptr;
	ss->finished = true;
}

}  // namespace

int LaunchSubScript(lua_State* L)
{
	const char* script = luaL_checkstring(L, 1);
	const char* funcList = luaL_checkstring(L, 2);
	const char* subList = luaL_checkstring(L, 3);
	auto ss = std::make_shared<SubScript>();
	ss->id = gNextId++;
	lua_State* S = luaL_newstate();
	if (!S) {
		lua_pushnil(L);
		return 1;
	}
	ss->L = S;
	RegisterCommon(S);
	lua_pushlightuserdata(S, ss.get());
	lua_setfield(S, LUA_REGISTRYINDEX, "pobsubscript");
	lua_getglobal(S, "os");
	lua_pushcfunction(S, l_noop);
	lua_setfield(S, -2, "exit");
	lua_pop(S, 1);
	RegisterList(S, funcList, l_SubFunc);
	RegisterList(S, subList, l_SubSub);
	lua_sethook(S, HookStop, LUA_MASKCOUNT, 1000);
	lua_pushcfunction(S, Traceback);
	if (luaL_loadstring(S, script) != 0) {
		std::string msg = lua_tostring(S, -1);
		lua_close(S);
		return luaL_error(L, "%s", msg.c_str());
	}
	Values args = Collect(L, 4, lua_gettop(L));
	int nargs = Push(S, args);
	gScripts[ss->id] = ss;
	ss->thread = std::thread(ThreadMain, ss, nargs);
	ss->thread.detach();
	lua_pushlightuserdata(L, (void*)(intptr_t)ss->id);
	return 1;
}

void AbortSubScript(lua_State* L, int id)
{
	auto it = gScripts.find(id);
	if (it == gScripts.end()) return;
	auto ss = it->second;
	{
		std::lock_guard<std::mutex> lk(ss->m);
		ss->aborted = true;
	}
	ss->cv.notify_all();
	gScripts.erase(it);  // the detached thread keeps its own reference and cleans up
}

bool IsSubScriptRunning(int id)
{
	return gScripts.count(id) != 0;
}

bool AnySubScripts()
{
	return !gScripts.empty();
}

void SubScriptsFrame(lua_State* L)
{
	std::vector<int> ids;
	for (auto& kv : gScripts) ids.push_back(kv.first);
	for (int id : ids) {
		auto it = gScripts.find(id);
		if (it == gScripts.end()) continue;
		auto ss = it->second;
		bool didFinish = ss->finished;
		// fire-and-forget calls
		std::deque<Call> calls;
		{
			std::lock_guard<std::mutex> lk(ss->m);
			calls.swap(ss->subCalls);
		}
		for (auto& c : calls) {
			int extra = PushCallback(L, "OnSubCall");
			if (extra >= 0) {
				lua_pushstring(L, c.name.c_str());
				int n = Push(L, c.args);
				PCallMain(L, extra + n + 1, 0);
			}
		}
		// blocking call
		bool waiting;
		Call fc;
		{
			std::lock_guard<std::mutex> lk(ss->m);
			waiting = ss->funcWaiting && !ss->funcDone;
			if (waiting) fc = ss->funcCall;
		}
		if (waiting) {
			Values result;
			int top = lua_gettop(L);
			int extra = PushCallback(L, "OnSubCall");
			if (extra >= 0) {
				lua_pushstring(L, fc.name.c_str());
				int n = Push(L, fc.args);
				if (PCallMain(L, extra + n + 1, LUA_MULTRET)) {
					result = Collect(L, top + 1, lua_gettop(L));
				}
				lua_settop(L, top);
			}
			{
				std::lock_guard<std::mutex> lk(ss->m);
				ss->funcResult = std::move(result);
				ss->funcDone = true;
			}
			ss->cv.notify_all();
		}
		if (didFinish) {
			gScripts.erase(id);
			if (ss->failed) {
				int extra = PushCallback(L, "OnSubError");
				if (extra >= 0) {
					lua_pushlightuserdata(L, (void*)(intptr_t)id);
					lua_pushstring(L, ss->error.c_str());
					PCallMain(L, extra + 2, 0);
				}
			} else {
				int extra = PushCallback(L, "OnSubFinished");
				if (extra >= 0) {
					lua_pushlightuserdata(L, (void*)(intptr_t)id);
					int n = Push(L, ss->results);
					PCallMain(L, extra + 1 + n, 0);
				}
			}
		}
	}
}

void ShutdownSubScripts()
{
	for (auto& kv : gScripts) {
		std::lock_guard<std::mutex> lk(kv.second->m);
		kv.second->aborted = true;
		kv.second->cv.notify_all();
	}
	gScripts.clear();
}
