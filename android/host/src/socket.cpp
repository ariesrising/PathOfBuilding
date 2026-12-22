// Path of Building mobile host: a minimal LuaSocket-compatible "socket" module.
// Covers what LaunchServer.lua needs for the Path of Exile account login: a TCP server
// on localhost that the browser is redirected to after signing in.
#include "pob_host.h"

#include <arpa/inet.h>
#include <cerrno>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

namespace {

const char* kMeta = "pobsocketmeta";

struct Sock {
	int fd;
	double timeout;      // seconds, < 0 = block forever
	std::string buf;     // received but not yet returned
};

Sock* Check(lua_State* L)
{
	return (Sock*)luaL_checkudata(L, 1, kMeta);
}

int PushSock(lua_State* L, int fd)
{
	Sock* s = (Sock*)lua_newuserdata(L, sizeof(Sock));
	new (s) Sock();
	s->fd = fd;
	s->timeout = -1;
	luaL_getmetatable(L, kMeta);
	lua_setmetatable(L, -2);
	return 1;
}

int Fail(lua_State* L, const char* msg)
{
	lua_pushnil(L);
	lua_pushstring(L, msg);
	return 2;
}

// Wait until the socket is readable; false on timeout
bool WaitReadable(Sock* s)
{
	if (s->timeout < 0) return true;
	pollfd p{s->fd, POLLIN, 0};
	int ms = (int)std::lround(s->timeout * 1000);
	int r;
	do {
		r = poll(&p, 1, ms);
	} while (r < 0 && errno == EINTR);
	return r > 0;
}

int l_tcp(lua_State* L)
{
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) return Fail(L, strerror(errno));
	int one = 1;
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	return PushSock(L, fd);
}

int l_bind(lua_State* L)
{
	Sock* s = Check(L);
	const char* host = luaL_checkstring(L, 2);
	int port = (int)luaL_checkinteger(L, 3);
	sockaddr_in a{};
	a.sin_family = AF_INET;
	a.sin_port = htons((uint16_t)port);
	if (!strcmp(host, "localhost") || !strcmp(host, "127.0.0.1")) {
		a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	} else if (!strcmp(host, "*") || !strcmp(host, "0.0.0.0")) {
		a.sin_addr.s_addr = htonl(INADDR_ANY);
	} else if (inet_pton(AF_INET, host, &a.sin_addr) != 1) {
		return Fail(L, "host not found");
	}
	if (bind(s->fd, (sockaddr*)&a, sizeof(a)) != 0) return Fail(L, strerror(errno));
	lua_pushinteger(L, 1);
	return 1;
}

int l_listen(lua_State* L)
{
	Sock* s = Check(L);
	int backlog = (int)luaL_optinteger(L, 2, 32);
	if (listen(s->fd, backlog) != 0) return Fail(L, strerror(errno));
	lua_pushinteger(L, 1);
	return 1;
}

int l_getsockname(lua_State* L)
{
	Sock* s = Check(L);
	sockaddr_in a{};
	socklen_t len = sizeof(a);
	if (getsockname(s->fd, (sockaddr*)&a, &len) != 0) return Fail(L, strerror(errno));
	char ip[INET_ADDRSTRLEN];
	inet_ntop(AF_INET, &a.sin_addr, ip, sizeof(ip));
	lua_pushstring(L, ip);
	lua_pushinteger(L, ntohs(a.sin_port));
	return 2;
}

int l_settimeout(lua_State* L)
{
	Sock* s = Check(L);
	s->timeout = lua_isnoneornil(L, 2) ? -1 : lua_tonumber(L, 2);
	lua_pushinteger(L, 1);
	return 1;
}

int l_accept(lua_State* L)
{
	Sock* s = Check(L);
	if (!WaitReadable(s)) return Fail(L, "timeout");
	int fd = accept(s->fd, nullptr, nullptr);
	if (fd < 0) return Fail(L, strerror(errno));
	return PushSock(L, fd);
}

// Read more data into the buffer; returns false on timeout/close
bool Fill(Sock* s, std::string& err)
{
	if (!WaitReadable(s)) {
		err = "timeout";
		return false;
	}
	char tmp[4096];
	ssize_t n;
	do {
		n = recv(s->fd, tmp, sizeof(tmp), 0);
	} while (n < 0 && errno == EINTR);
	if (n <= 0) {
		err = "closed";
		return false;
	}
	s->buf.append(tmp, (size_t)n);
	return true;
}

int l_receive(lua_State* L)
{
	Sock* s = Check(L);
	std::string err;
	if (lua_type(L, 2) == LUA_TNUMBER) {
		size_t want = (size_t)lua_tointeger(L, 2);
		while (s->buf.size() < want) {
			if (!Fill(s, err)) {
				lua_pushnil(L);
				lua_pushstring(L, err.c_str());
				lua_pushlstring(L, s->buf.data(), s->buf.size());
				s->buf.clear();
				return 3;
			}
		}
		lua_pushlstring(L, s->buf.data(), want);
		s->buf.erase(0, want);
		return 1;
	}
	const char* pat = luaL_optstring(L, 2, "*l");
	if (!strcmp(pat, "*a") || !strcmp(pat, "a")) {
		while (Fill(s, err)) {
		}
		lua_pushlstring(L, s->buf.data(), s->buf.size());
		s->buf.clear();
		return 1;
	}
	// line mode: up to LF, CR characters dropped
	while (true) {
		size_t nl = s->buf.find('\n');
		if (nl != std::string::npos) {
			std::string line = s->buf.substr(0, nl);
			s->buf.erase(0, nl + 1);
			line.erase(std::remove(line.begin(), line.end(), '\r'), line.end());
			lua_pushlstring(L, line.data(), line.size());
			return 1;
		}
		if (!Fill(s, err)) {
			lua_pushnil(L);
			lua_pushstring(L, err.c_str());
			lua_pushlstring(L, s->buf.data(), s->buf.size());
			s->buf.clear();
			return 3;
		}
	}
}

int l_send(lua_State* L)
{
	Sock* s = Check(L);
	size_t len;
	const char* data = luaL_checklstring(L, 2, &len);
	size_t sent = 0;
	while (sent < len) {
		ssize_t n = send(s->fd, data + sent, len - sent, MSG_NOSIGNAL);
		if (n < 0) {
			if (errno == EINTR) continue;
			lua_pushnil(L);
			lua_pushstring(L, "closed");
			lua_pushinteger(L, (lua_Integer)sent);
			return 3;
		}
		sent += (size_t)n;
	}
	lua_pushinteger(L, (lua_Integer)sent);
	return 1;
}

int l_close(lua_State* L)
{
	Sock* s = Check(L);
	if (s->fd >= 0) {
		close(s->fd);
		s->fd = -1;
	}
	lua_pushinteger(L, 1);
	return 1;
}

int l_gc(lua_State* L)
{
	Sock* s = Check(L);
	if (s->fd >= 0) close(s->fd);
	s->fd = -1;
	s->~Sock();
	return 0;
}

int l_gettime(lua_State* L)
{
	timeval tv;
	gettimeofday(&tv, nullptr);
	lua_pushnumber(L, tv.tv_sec + tv.tv_usec / 1e6);
	return 1;
}

int l_sleep(lua_State* L)
{
	double t = luaL_checknumber(L, 1);
	if (t > 0) usleep((useconds_t)(t * 1e6));
	return 0;
}

}  // namespace

int luaopen_pobsocket(lua_State* L)
{
	luaL_newmetatable(L, kMeta);
	lua_pushvalue(L, -1);
	lua_setfield(L, -2, "__index");
	static const luaL_Reg methods[] = {
		{"bind", l_bind}, {"listen", l_listen}, {"getsockname", l_getsockname},
		{"settimeout", l_settimeout}, {"accept", l_accept}, {"receive", l_receive},
		{"send", l_send}, {"close", l_close}, {"__gc", l_gc}, {nullptr, nullptr},
	};
	for (const luaL_Reg* r = methods; r->name; r++) {
		lua_pushcfunction(L, r->func);
		lua_setfield(L, -2, r->name);
	}
	lua_pop(L, 1);

	lua_newtable(L);
	lua_pushcfunction(L, l_tcp);
	lua_setfield(L, -2, "tcp");
	lua_pushcfunction(L, l_tcp);
	lua_setfield(L, -2, "tcp4");
	lua_pushcfunction(L, l_gettime);
	lua_setfield(L, -2, "gettime");
	lua_pushcfunction(L, l_sleep);
	lua_setfield(L, -2, "sleep");
	lua_pushstring(L, "LuaSocket 3.0 (Path of Building mobile subset)");
	lua_setfield(L, -2, "_VERSION");
	return 1;
}
