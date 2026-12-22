// Path of Building mobile host: the SimpleGraphic Lua API
#include "pob_host.h"

#include <zlib.h>
#include <cmath>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fnmatch.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string>
#include <vector>

lua_State* gL = nullptr;

extern "C" int luaopen_utf8(lua_State* L);
int luaopen_pobhttp(lua_State* L);
int luaopen_pobsocket(lua_State* L);

static const char* kAlignMap[] = {"LEFT", "CENTER", "RIGHT", "CENTER_X", "RIGHT_X", nullptr};
static const char* kFontMap[] = {"FIXED", "VAR", "VAR BOLD", "FONTIN SC", "FONTIN SC ITALIC", "FONTIN", "FONTIN ITALIC", nullptr};

static int ScaledHeight(lua_Number logical)
{
	float s = gRenderer->Scale();
	int h = (int)std::lround(logical * s);
	if (h <= 1) return 1;
	return (h + 1) & ~1;
}

// =========
// Callbacks
// =========

static int l_SetCallback(lua_State* L)
{
	luaL_checkstring(L, 1);
	lua_pushvalue(L, 1);
	if (lua_gettop(L) >= 3) lua_pushvalue(L, 2); else lua_pushnil(L);
	lua_settable(L, lua_upvalueindex(1));
	return 0;
}

static int l_GetCallback(lua_State* L)
{
	luaL_checkstring(L, 1);
	lua_pushvalue(L, 1);
	lua_gettable(L, lua_upvalueindex(1));
	return 1;
}

static int l_SetMainObject(lua_State* L)
{
	lua_pushstring(L, "MainObject");
	if (lua_gettop(L) >= 2) lua_pushvalue(L, 1); else lua_pushnil(L);
	lua_settable(L, lua_upvalueindex(1));
	return 0;
}

int PushCallback(lua_State* L, const char* name)
{
	lua_getfield(L, LUA_REGISTRYINDEX, "uicallbacks");
	lua_getfield(L, -1, name);
	if (lua_isfunction(L, -1)) {
		lua_remove(L, -2);
		return 0;
	}
	lua_pop(L, 1);
	lua_getfield(L, -1, "MainObject");
	lua_remove(L, -2);
	if (lua_istable(L, -1)) {
		lua_getfield(L, -1, name);
		if (lua_isfunction(L, -1)) {
			lua_insert(L, -2);
			return 1;
		}
		lua_pop(L, 2);
	} else {
		lua_pop(L, 1);
	}
	return -1;
}

static int Traceback(lua_State* L)
{
	if (!lua_isstring(L, 1)) return 1;
	lua_getglobal(L, "debug");
	if (!lua_istable(L, -1)) { lua_pop(L, 1); return 1; }
	lua_getfield(L, -1, "traceback");
	if (!lua_isfunction(L, -1)) { lua_pop(L, 2); return 1; }
	lua_pushvalue(L, 1);
	lua_pushinteger(L, 2);
	lua_call(L, 2, 1);
	return 1;
}

bool PCallMain(lua_State* L, int narg, int nret)
{
	int base = lua_gettop(L) - narg;  // function index
	lua_pushcfunction(L, Traceback);
	lua_insert(L, base);
	chdir(gHost.workDir.c_str());
	int err = lua_pcall(L, narg, nret, base);
	lua_remove(L, base);
	if (err && !gHost.didExit) {
		const char* msg = lua_tostring(L, -1);
		HostLog("--- SCRIPT ERROR ---\n%s", msg ? msg : "?");
		gHost.exitMsg = std::string("--- SCRIPT ERROR ---\n") + (msg ? msg : "?");
		gHost.didExit = true;
		lua_pop(L, 1);
		return false;
	}
	return !err;
}

// =============
// Image handles
// =============

struct ImgHandle {
	Texture* tex;
};

static ImgHandle* CheckImg(lua_State* L)
{
	ImgHandle* h = (ImgHandle*)luaL_checkudata(L, 1, "uiimghandlemeta");
	return h;
}

static int l_NewImageHandle(lua_State* L)
{
	ImgHandle* h = (ImgHandle*)lua_newuserdata(L, sizeof(ImgHandle));
	h->tex = nullptr;
	luaL_getmetatable(L, "uiimghandlemeta");
	lua_setmetatable(L, -2);
	return 1;
}

static int l_imgGC(lua_State* L)
{
	ImgHandle* h = CheckImg(L);
	if (h->tex) gRenderer->ReleaseTexture(h->tex);
	h->tex = nullptr;
	return 0;
}

static std::string ResolvePath(const char* p)
{
	if (p[0] == '/') return p;
	return gHost.workDir + "/" + p;
}

static int l_imgLoad(lua_State* L)
{
	ImgHandle* h = CheckImg(L);
	const char* fn = luaL_checkstring(L, 2);
	int n = lua_gettop(L);
	int flags = 0;
	for (int i = 3; i <= n; i++) {
		if (!lua_isstring(L, i)) continue;
		const char* f = lua_tostring(L, i);
		if (!strcmp(f, "ASYNC")) flags |= TF_ASYNC;
		else if (!strcmp(f, "CLAMP")) flags |= TF_CLAMP;
		else if (!strcmp(f, "MIPMAP")) flags |= TF_MIPMAP;
		else if (!strcmp(f, "NEAREST")) flags |= TF_NEAREST;
	}
	if (h->tex) gRenderer->ReleaseTexture(h->tex);
	h->tex = gRenderer->AcquireTexture(ResolvePath(fn), flags);
	return 0;
}

static int l_imgUnload(lua_State* L)
{
	ImgHandle* h = CheckImg(L);
	if (h->tex) gRenderer->ReleaseTexture(h->tex);
	h->tex = nullptr;
	return 0;
}

static int l_imgIsValid(lua_State* L)
{
	ImgHandle* h = CheckImg(L);
	lua_pushboolean(L, h->tex != nullptr);
	return 1;
}

static int l_imgIsLoading(lua_State* L)
{
	ImgHandle* h = CheckImg(L);
	lua_pushboolean(L, h->tex && (h->tex->status == 0 || h->tex->status == 1));
	return 1;
}

static int l_imgSetLoadingPriority(lua_State* L)
{
	return 0;
}

static int l_imgImageSize(lua_State* L)
{
	ImgHandle* h = CheckImg(L);
	int w = 0, hh = 0;
	if (h->tex && h->tex->status == 2) {
		w = h->tex->width;
		hh = h->tex->height;
	}
	lua_pushinteger(L, w);
	lua_pushinteger(L, hh);
	return 2;
}

static int l_NewArtHandle(lua_State* L)
{
	return 0;  // not used by Path of Building
}

// =========
// Rendering
// =========

static int l_RenderInit(lua_State* L) { return 0; }

static int l_GetScreenSize(lua_State* L)
{
	lua_pushinteger(L, gRenderer->ScreenW());
	lua_pushinteger(L, gRenderer->ScreenH());
	return 2;
}

static int l_GetScreenScale(lua_State* L)
{
	lua_pushnumber(L, gRenderer->Scale());
	return 1;
}

static int l_SetClearColor(lua_State* L)
{
	float a = lua_gettop(L) >= 4 && !lua_isnil(L, 4) ? (float)lua_tonumber(L, 4) : 1.0f;
	gRenderer->SetClearColor((float)lua_tonumber(L, 1), (float)lua_tonumber(L, 2), (float)lua_tonumber(L, 3), a);
	return 0;
}

static int l_SetDrawLayer(lua_State* L)
{
	int n = lua_gettop(L);
	if (lua_isnil(L, 1)) {
		gRenderer->SetDrawSubLayer((int)lua_tointeger(L, 2));
	} else if (n >= 2) {
		gRenderer->SetDrawLayer((int)lua_tointeger(L, 1), (int)lua_tointeger(L, 2));
	} else {
		gRenderer->SetDrawLayer((int)lua_tointeger(L, 1), 0);
	}
	return 0;
}

static int l_GetDrawLayer(lua_State* L)
{
	lua_pushinteger(L, gRenderer->GetDrawSubLayer());
	return 1;
}

static int l_SetViewport(lua_State* L)
{
	if (lua_gettop(L) >= 4) {
		float s = gRenderer->Scale();
		int x = (int)std::lround(lua_tonumber(L, 1) * s);
		int y = (int)std::lround(lua_tonumber(L, 2) * s);
		int w = (int)std::ceil(lua_tonumber(L, 3) * s);
		int h = (int)std::ceil(lua_tonumber(L, 4) * s);
		gRenderer->SetViewport(x, y, w, h);
	} else {
		gRenderer->SetViewport();
	}
	return 0;
}

static float gLastColor[4] = {1, 1, 1, 1};

static int l_SetDrawColor(lua_State* L)
{
	float col[4] = {1, 1, 1, 1};
	if (lua_type(L, 1) == LUA_TSTRING) {
		const char* s = lua_tostring(L, 1);
		int len = IsColorEscape(s);
		ReadColorEscape(s, len, col);
		col[3] = 1.0f;
	} else {
		for (int i = 1; i <= 3; i++) col[i - 1] = (float)luaL_checknumber(L, i);
		col[3] = (lua_gettop(L) >= 4 && !lua_isnil(L, 4)) ? (float)luaL_checknumber(L, 4) : 1.0f;
	}
	gRenderer->SetDrawColor(col);
	memcpy(gLastColor, gRenderer->DrawColor(), sizeof(gLastColor));
	return 0;
}

static int l_GetDrawColor(lua_State* L)
{
	for (int i = 0; i < 4; i++) lua_pushnumber(L, gLastColor[i]);
	return 4;
}

static Texture* ArgTex(lua_State* L, int k)
{
	if (lua_isnil(L, k)) return nullptr;
	ImgHandle* h = (ImgHandle*)luaL_checkudata(L, k, "uiimghandlemeta");
	if (!h->tex) return nullptr;
	return h->tex;
}

static int l_DrawImage(lua_State* L)
{
	int n = lua_gettop(L);
	if (n < 5) return luaL_error(L, "Usage: DrawImage({imgHandle|nil}, left, top, width, height[, tcLeft, tcTop, tcRight, tcBottom])");
	Texture* tex = ArgTex(L, 1);
	if (!lua_isnil(L, 1) && !tex) return 0;  // unloaded handle draws nothing
	float s = gRenderer->Scale();
	float x = (float)luaL_checknumber(L, 2) * s;
	float y = (float)luaL_checknumber(L, 3) * s;
	float w = (float)luaL_checknumber(L, 4) * s;
	float h = (float)luaL_checknumber(L, 5) * s;
	float u1 = 0, v1 = 0, u2 = 1, v2 = 1;
	if (n >= 9) {
		u1 = (float)luaL_checknumber(L, 6);
		v1 = (float)luaL_checknumber(L, 7);
		u2 = (float)luaL_checknumber(L, 8);
		v2 = (float)luaL_checknumber(L, 9);
	}
	float xy[8] = {x, y, x + w, y, x + w, y + h, x, y + h};
	float uv[8] = {u1, v1, u2, v1, u2, v2, u1, v2};
	gRenderer->DrawQuad(tex, xy, uv);
	return 0;
}

static int l_DrawImageQuad(lua_State* L)
{
	int n = lua_gettop(L);
	if (n < 9) return luaL_error(L, "Usage: DrawImageQuad({imgHandle|nil}, x1, y1, x2, y2, x3, y3, x4, y4[, s1, t1, s2, t2, s3, t3, s4, t4])");
	Texture* tex = ArgTex(L, 1);
	if (!lua_isnil(L, 1) && !tex) return 0;
	float s = gRenderer->Scale();
	float xy[8];
	for (int i = 0; i < 8; i++) xy[i] = (float)luaL_checknumber(L, 2 + i) * s;
	float uv[8] = {0, 0, 1, 0, 1, 1, 0, 1};
	if (n >= 17) {
		for (int i = 0; i < 8; i++) uv[i] = (float)luaL_checknumber(L, 10 + i);
	}
	gRenderer->DrawQuad(tex, xy, uv);
	return 0;
}

static int l_DrawString(lua_State* L)
{
	float s = gRenderer->Scale();
	float left = (float)lua_tonumber(L, 1) * s;
	float top = (float)lua_tonumber(L, 2) * s;
	int align = luaL_checkoption(L, 3, "LEFT", kAlignMap);
	int height = ScaledHeight(lua_tonumber(L, 4));
	int font = luaL_checkoption(L, 5, "FIXED", kFontMap);
	const char* str = luaL_checkstring(L, 6);
	gRenderer->DrawString(left, top, align, height, font, str);
	memcpy(gLastColor, gRenderer->DrawColor(), sizeof(gLastColor));
	return 0;
}

static int l_DrawStringWidth(lua_State* L)
{
	float s = gRenderer->Scale();
	int height = ScaledHeight(lua_tonumber(L, 1));
	int font = luaL_checkoption(L, 2, "FIXED", kFontMap);
	const char* str = luaL_checkstring(L, 3);
	lua_pushnumber(L, gRenderer->DrawStringWidth(height, font, str) / s);
	return 1;
}

static int l_DrawStringCursorIndex(lua_State* L)
{
	float s = gRenderer->Scale();
	int height = ScaledHeight(lua_tonumber(L, 1));
	int font = luaL_checkoption(L, 2, "FIXED", kFontMap);
	const char* str = luaL_checkstring(L, 3);
	int cx = (int)std::lround(lua_tonumber(L, 4) * s);
	int cy = (int)std::lround(lua_tonumber(L, 5) * s);
	lua_pushinteger(L, gRenderer->DrawStringCursorIndex(height, font, str, cx, cy) + 1);
	return 1;
}

static int l_SetDPIScaleOverridePercent(lua_State* L)
{
	gRenderer->SetScaleOverridePercent((int)lua_tointeger(L, 1));
	return 0;
}

static int l_GetDPIScaleOverridePercent(lua_State* L)
{
	lua_pushinteger(L, gRenderer->ScaleOverridePercent());
	return 1;
}

static int l_StripEscapes(lua_State* L)
{
	const char* s = luaL_checkstring(L, 1);
	std::string out;
	while (*s) {
		int e = IsColorEscape(s);
		if (e) s += e; else out.push_back(*s++);
	}
	lua_pushlstring(L, out.data(), out.size());
	return 1;
}

static int l_GetAsyncCount(lua_State* L)
{
	lua_pushinteger(L, gRenderer->AsyncCount());
	return 1;
}

// ============
// File search
// ============

struct SearchEntry { std::string name; long long size; double mtime; };
struct SearchHandle { std::vector<SearchEntry>* list; size_t idx; };

static int l_NewFileSearch(lua_State* L)
{
	std::string spec = luaL_checkstring(L, 1);
	bool dirOnly = lua_toboolean(L, 2) != 0;
	if (spec[0] != '/') spec = gHost.workDir + "/" + spec;
	size_t slash = spec.find_last_of('/');
	std::string dir = slash == std::string::npos ? "." : spec.substr(0, slash);
	std::string pat = slash == std::string::npos ? spec : spec.substr(slash + 1);
	if (dir.empty()) dir = "/";
	if (!pat.empty() && pat[0] != '*') {
		FetchEnsurePattern(dir, pat, [](const char* p, const char* n, int) { return fnmatch(p, n, FNM_CASEFOLD); });
	}
	DIR* d = opendir(dir.c_str());
	if (!d) return 0;
	auto* list = new std::vector<SearchEntry>();
	while (dirent* e = readdir(d)) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
		if (fnmatch(pat.c_str(), e->d_name, FNM_CASEFOLD) != 0) continue;
		std::string full = dir + "/" + e->d_name;
		struct stat st;
		if (stat(full.c_str(), &st) != 0) continue;
		bool isDir = S_ISDIR(st.st_mode);
		if (isDir != dirOnly) continue;
		list->push_back({e->d_name, (long long)st.st_size, (double)st.st_mtime});
	}
	closedir(d);
	if (list->empty()) {
		delete list;
		return 0;
	}
	SearchHandle* h = (SearchHandle*)lua_newuserdata(L, sizeof(SearchHandle));
	h->list = list;
	h->idx = 0;
	luaL_getmetatable(L, "uisearchhandlemeta");
	lua_setmetatable(L, -2);
	return 1;
}

static SearchHandle* CheckSearch(lua_State* L)
{
	return (SearchHandle*)luaL_checkudata(L, 1, "uisearchhandlemeta");
}

static int l_searchGC(lua_State* L)
{
	SearchHandle* h = CheckSearch(L);
	delete h->list;
	h->list = nullptr;
	return 0;
}

static int l_searchNextFile(lua_State* L)
{
	SearchHandle* h = CheckSearch(L);
	if (!h->list || h->idx + 1 >= h->list->size()) return 0;
	h->idx++;
	lua_pushboolean(L, 1);
	return 1;
}

static int l_searchGetFileName(lua_State* L)
{
	SearchHandle* h = CheckSearch(L);
	if (!h->list) return 0;
	lua_pushstring(L, (*h->list)[h->idx].name.c_str());
	return 1;
}

static int l_searchGetFileSize(lua_State* L)
{
	SearchHandle* h = CheckSearch(L);
	if (!h->list) return 0;
	lua_pushnumber(L, (lua_Number)(*h->list)[h->idx].size);
	return 1;
}

static int l_searchGetFileModifiedTime(lua_State* L)
{
	SearchHandle* h = CheckSearch(L);
	if (!h->list) return 0;
	lua_pushnumber(L, (*h->list)[h->idx].mtime);
	return 1;
}

static int l_GetCloudProvider(lua_State* L) { return 0; }

// ======
// System
// ======

static int l_SetWindowTitle(lua_State* L)
{
	if (gHost.window) SDL_SetWindowTitle(gHost.window, luaL_checkstring(L, 1));
	return 0;
}

static int l_GetCursorPos(lua_State* L)
{
	float s = gRenderer->Scale();
	lua_pushinteger(L, (lua_Integer)std::lround(gHost.cursorX / s));
	lua_pushinteger(L, (lua_Integer)std::lround(gHost.cursorY / s));
	return 2;
}

static int l_SetCursorPos(lua_State* L)
{
	float s = gRenderer->Scale();
	gHost.cursorX = (int)std::lround(lua_tonumber(L, 1) * s);
	gHost.cursorY = (int)std::lround(lua_tonumber(L, 2) * s);
	return 0;
}

static int l_ShowCursor(lua_State* L) { return 0; }

static int l_IsKeyDown(lua_State* L)
{
	lua_pushboolean(L, HostIsKeyDown(luaL_checkstring(L, 1)));
	return 1;
}

static int l_Copy(lua_State* L)
{
	SDL_SetClipboardText(luaL_checkstring(L, 1));
	return 0;
}

static int l_Paste(lua_State* L)
{
	if (!SDL_HasClipboardText()) return 0;
	char* t = SDL_GetClipboardText();
	if (!t) return 0;
	lua_pushstring(L, t);
	SDL_free(t);
	return 1;
}

static int l_Deflate(lua_State* L)
{
	size_t inLen;
	const char* in = luaL_checklstring(L, 1, &inLen);
	bool gzip = lua_toboolean(L, 2) != 0;
	z_stream z;
	memset(&z, 0, sizeof(z));
	deflateInit2(&z, Z_BEST_COMPRESSION, Z_DEFLATED, MAX_WBITS + (gzip ? 16 : 0), 8, Z_DEFAULT_STRATEGY);
	uLong outSz = deflateBound(&z, (uLong)inLen);
	std::vector<unsigned char> out(outSz);
	z.next_in = (Bytef*)in;
	z.avail_in = (uInt)inLen;
	z.next_out = out.data();
	z.avail_out = (uInt)outSz;
	int err = deflate(&z, Z_FINISH);
	deflateEnd(&z);
	if (err == Z_STREAM_END) {
		lua_pushlstring(L, (const char*)out.data(), z.total_out);
		return 1;
	}
	lua_pushnil(L);
	lua_pushstring(L, zError(err));
	return 2;
}

static int l_Inflate(lua_State* L)
{
	size_t inLen;
	const char* in = luaL_checklstring(L, 1, &inLen);
	size_t outSz = std::max<size_t>(inLen * 4, 1024);
	std::vector<unsigned char> out(outSz);
	z_stream z;
	memset(&z, 0, sizeof(z));
	z.next_in = (Bytef*)in;
	z.avail_in = (uInt)inLen;
	z.next_out = out.data();
	z.avail_out = (uInt)outSz;
	inflateInit2(&z, MAX_WBITS + 32);
	int err;
	while ((err = inflate(&z, Z_NO_FLUSH)) == Z_OK) {
		if (z.avail_out == 0) {
			if (outSz > (512u << 20)) break;
			size_t newSz = outSz * 2;
			out.resize(newSz);
			z.next_out = out.data() + outSz;
			z.avail_out = (uInt)(newSz - outSz);
			outSz = newSz;
		}
	}
	inflateEnd(&z);
	if (err == Z_STREAM_END) {
		lua_pushlstring(L, (const char*)out.data(), z.total_out);
		return 1;
	}
	lua_pushnil(L);
	lua_pushstring(L, zError(err));
	return 2;
}

static int l_GetTime(lua_State* L)
{
	lua_pushinteger(L, HostTime());
	return 1;
}

static int l_GetScriptPath(lua_State* L)
{
	lua_pushstring(L, gHost.scriptPath.c_str());
	return 1;
}

static int l_GetRuntimePath(lua_State* L)
{
	lua_pushstring(L, gHost.runtimePath.c_str());
	return 1;
}

static int l_GetUserPath(lua_State* L)
{
	lua_pushstring(L, gHost.userPath.c_str());
	return 1;
}

static int l_MakeDir(lua_State* L)
{
	std::string p = luaL_checkstring(L, 1);
	if (mkdir(p.c_str(), 0775) != 0 && errno != EEXIST) {
		lua_pushnil(L);
		lua_pushstring(L, strerror(errno));
		return 2;
	}
	lua_pushboolean(L, 1);
	return 1;
}

static bool RemoveRecursive(const std::string& p)
{
	DIR* d = opendir(p.c_str());
	if (d) {
		while (dirent* e = readdir(d)) {
			if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
			std::string full = p + "/" + e->d_name;
			struct stat st;
			if (lstat(full.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) RemoveRecursive(full);
			else unlink(full.c_str());
		}
		closedir(d);
	}
	return rmdir(p.c_str()) == 0;
}

static int l_RemoveDir(lua_State* L)
{
	std::string p = luaL_checkstring(L, 1);
	bool rec = lua_toboolean(L, 2) != 0;
	bool ok = rec ? RemoveRecursive(p) : rmdir(p.c_str()) == 0;
	if (!ok) {
		lua_pushnil(L);
		lua_pushstring(L, strerror(errno));
		return 2;
	}
	lua_pushboolean(L, 1);
	return 1;
}

static int l_SetWorkDir(lua_State* L)
{
	std::string p = luaL_checkstring(L, 1);
	if (p[0] != '/') p = gHost.workDir + "/" + p;
	if (chdir(p.c_str()) == 0) gHost.workDir = p;
	return 0;
}

static int l_GetWorkDir(lua_State* L)
{
	lua_pushstring(L, gHost.workDir.c_str());
	return 1;
}

static int l_LaunchSubScript(lua_State* L) { return LaunchSubScript(L); }

static int l_AbortSubScript(lua_State* L)
{
	AbortSubScript(L, (int)(intptr_t)lua_touserdata(L, 1));
	return 0;
}

static int l_IsSubScriptRunning(lua_State* L)
{
	lua_pushboolean(L, IsSubScriptRunning((int)(intptr_t)lua_touserdata(L, 1)));
	return 1;
}

static std::string ModuleFile(const char* modName)
{
	std::string fn = modName;
	size_t slash = fn.find_last_of('/');
	size_t dot = fn.find_last_of('.');
	if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) fn += ".lua";
	if (fn[0] != '/') fn = gHost.scriptPath + "/" + fn;
	if (access(fn.c_str(), F_OK) != 0) FetchEnsure(fn);
	return fn;
}

static int l_LoadModule(lua_State* L)
{
	int n = lua_gettop(L);
	std::string fn = ModuleFile(luaL_checkstring(L, 1));
	if (luaL_loadfile(L, fn.c_str()) != 0) {
		return luaL_error(L, "LoadModule() error loading '%s':\n%s", fn.c_str(), lua_tostring(L, -1));
	}
	lua_replace(L, 1);
	lua_call(L, n - 1, LUA_MULTRET);
	return lua_gettop(L);
}

static int l_PLoadModule(lua_State* L)
{
	int n = lua_gettop(L);
	std::string fn = ModuleFile(luaL_checkstring(L, 1));
	if (luaL_loadfile(L, fn.c_str()) != 0) {
		return 1;  // error message
	}
	lua_replace(L, 1);
	lua_pushcfunction(L, Traceback);
	lua_insert(L, 1);
	if (lua_pcall(L, n - 1, LUA_MULTRET, 1) != 0) {
		return 1;
	}
	lua_pushnil(L);
	lua_replace(L, 1);
	return lua_gettop(L);
}

static int l_PCall(lua_State* L)
{
	int n = lua_gettop(L);
	lua_pushcfunction(L, Traceback);
	lua_insert(L, 1);
	if (lua_pcall(L, n - 1, LUA_MULTRET, 1) != 0) {
		return 1;
	}
	lua_pushnil(L);
	lua_replace(L, 1);
	return lua_gettop(L);
}

static int l_ConPrintf(lua_State* L)
{
	int n = lua_gettop(L);
	lua_getglobal(L, "string");
	lua_getfield(L, -1, "format");
	lua_remove(L, -2);
	lua_insert(L, 1);
	lua_call(L, n, 1);
	HostLog("%s", lua_tostring(L, 1));
	return 0;
}

static int l_ConPrintTable(lua_State* L) { return 0; }
static int l_ConExecute(lua_State* L) { return 0; }
static int l_ConClear(lua_State* L) { return 0; }

static int l_print(lua_State* L)
{
	int n = lua_gettop(L);
	std::string out;
	lua_getglobal(L, "tostring");
	for (int i = 1; i <= n; i++) {
		lua_pushvalue(L, -1);
		lua_pushvalue(L, i);
		lua_call(L, 1, 1);
		const char* s = lua_tostring(L, -1);
		if (i > 1) out += " ";
		out += s ? s : "";
		lua_pop(L, 1);
	}
	HostLog("%s", out.c_str());
	return 0;
}

static int l_SpawnProcess(lua_State* L) { return 0; }

static int l_OpenURL(lua_State* L)
{
	if (!PlatformOpenURL(luaL_checkstring(L, 1))) {
		lua_pushstring(L, "Could not open the link");
		return 1;
	}
	return 0;
}

static int l_SetProfiling(lua_State* L) { return 0; }
static int l_TakeScreenshot(lua_State* L) { return 0; }

static int l_Restart(lua_State* L)
{
	gHost.restartFlag = true;
	return 0;
}

static int l_Exit(lua_State* L)
{
	if (lua_gettop(L) >= 1 && !lua_isnil(L, 1)) gHost.exitMsg = lua_tostring(L, 1);
	gHost.didExit = true;
	return 0;
}

static int l_SetForeground(lua_State* L) { return 0; }

static int l_ShowKeyboard(lua_State* L)
{
	// (focus, focusCameFromTapOnIt)
	bool focus = lua_toboolean(L, 1) != 0;
	bool tapped = lua_gettop(L) < 2 || lua_toboolean(L, 2) != 0;
	if (!focus) PlatformSetTextInput(false);
	else if (tapped) PlatformSetTextInput(true);
	return 0;
}

// ===========
// Registration
// ===========

#define ADDFUNC(n) lua_pushcfunction(L, l_##n); lua_setglobal(L, #n)

void RegisterCommon(lua_State* L)
{
	luaL_openlibs(L);
	// package.path: script dir and its lua/ folder (runtime libs: dkjson, xml, sha1, lcurl shim, ...)
	lua_getglobal(L, "package");
	std::string p = gHost.scriptPath + "/?.lua;" + gHost.scriptPath + "/lua/?.lua;" + gHost.scriptPath + "/lua/?/init.lua";
	lua_pushstring(L, p.c_str());
	lua_setfield(L, -2, "path");
	lua_pushstring(L, "");
	lua_setfield(L, -2, "cpath");
	lua_getfield(L, -1, "preload");
	lua_pushcfunction(L, luaopen_utf8);
	lua_setfield(L, -2, "lua-utf8");
	lua_pushcfunction(L, luaopen_pobhttp);
	lua_setfield(L, -2, "pobhttp");
	lua_pushcfunction(L, luaopen_pobsocket);
	lua_setfield(L, -2, "socket");
	lua_pop(L, 2);
	lua_pushboolean(L, 1);
	lua_setglobal(L, "PLATFORM_MOBILE");
#ifdef __ANDROID__
	lua_pushstring(L, "android");
#else
	lua_pushstring(L, "linux");
#endif
	lua_setglobal(L, "PLATFORM_NAME");
}

void RegisterApi(lua_State* L, bool)
{
	RegisterCommon(L);
	RegisterFetch(L);

	lua_newtable(L);  // callbacks table
	lua_pushvalue(L, -1); lua_pushcclosure(L, l_SetCallback, 1); lua_setglobal(L, "SetCallback");
	lua_pushvalue(L, -1); lua_pushcclosure(L, l_GetCallback, 1); lua_setglobal(L, "GetCallback");
	lua_pushvalue(L, -1); lua_pushcclosure(L, l_SetMainObject, 1); lua_setglobal(L, "SetMainObject");
	lua_setfield(L, LUA_REGISTRYINDEX, "uicallbacks");

	luaL_newmetatable(L, "uiimghandlemeta");
	lua_pushvalue(L, -1); lua_setfield(L, -2, "__index");
	lua_pushcfunction(L, l_imgGC); lua_setfield(L, -2, "__gc");
	lua_pushcfunction(L, l_imgLoad); lua_setfield(L, -2, "Load");
	lua_pushcfunction(L, l_imgUnload); lua_setfield(L, -2, "Unload");
	lua_pushcfunction(L, l_imgIsValid); lua_setfield(L, -2, "IsValid");
	lua_pushcfunction(L, l_imgIsLoading); lua_setfield(L, -2, "IsLoading");
	lua_pushcfunction(L, l_imgSetLoadingPriority); lua_setfield(L, -2, "SetLoadingPriority");
	lua_pushcfunction(L, l_imgImageSize); lua_setfield(L, -2, "ImageSize");
	lua_pop(L, 1);
	ADDFUNC(NewImageHandle);
	ADDFUNC(NewArtHandle);

	luaL_newmetatable(L, "uisearchhandlemeta");
	lua_pushvalue(L, -1); lua_setfield(L, -2, "__index");
	lua_pushcfunction(L, l_searchGC); lua_setfield(L, -2, "__gc");
	lua_pushcfunction(L, l_searchNextFile); lua_setfield(L, -2, "NextFile");
	lua_pushcfunction(L, l_searchGetFileName); lua_setfield(L, -2, "GetFileName");
	lua_pushcfunction(L, l_searchGetFileSize); lua_setfield(L, -2, "GetFileSize");
	lua_pushcfunction(L, l_searchGetFileModifiedTime); lua_setfield(L, -2, "GetFileModifiedTime");
	lua_pop(L, 1);
	ADDFUNC(NewFileSearch);

	ADDFUNC(RenderInit);
	ADDFUNC(GetScreenSize);
	ADDFUNC(GetScreenScale);
	ADDFUNC(SetClearColor);
	ADDFUNC(SetDrawLayer);
	ADDFUNC(GetDrawLayer);
	ADDFUNC(SetViewport);
	ADDFUNC(SetDrawColor);
	ADDFUNC(GetDrawColor);
	ADDFUNC(DrawImage);
	ADDFUNC(DrawImageQuad);
	ADDFUNC(DrawString);
	ADDFUNC(DrawStringWidth);
	ADDFUNC(DrawStringCursorIndex);
	ADDFUNC(SetDPIScaleOverridePercent);
	ADDFUNC(GetDPIScaleOverridePercent);
	ADDFUNC(StripEscapes);
	ADDFUNC(GetAsyncCount);
	ADDFUNC(GetCloudProvider);
	ADDFUNC(SetWindowTitle);
	ADDFUNC(GetCursorPos);
	ADDFUNC(SetCursorPos);
	ADDFUNC(ShowCursor);
	ADDFUNC(IsKeyDown);
	ADDFUNC(Copy);
	ADDFUNC(Paste);
	ADDFUNC(Deflate);
	ADDFUNC(Inflate);
	ADDFUNC(GetTime);
	ADDFUNC(GetScriptPath);
	ADDFUNC(GetRuntimePath);
	ADDFUNC(GetUserPath);
	ADDFUNC(MakeDir);
	ADDFUNC(RemoveDir);
	ADDFUNC(SetWorkDir);
	ADDFUNC(GetWorkDir);
	ADDFUNC(LaunchSubScript);
	ADDFUNC(AbortSubScript);
	ADDFUNC(IsSubScriptRunning);
	ADDFUNC(LoadModule);
	ADDFUNC(PLoadModule);
	ADDFUNC(PCall);
	ADDFUNC(ConPrintf);
	ADDFUNC(ConPrintTable);
	ADDFUNC(ConExecute);
	ADDFUNC(ConClear);
	ADDFUNC(print);
	ADDFUNC(SpawnProcess);
	ADDFUNC(OpenURL);
	ADDFUNC(SetProfiling);
	ADDFUNC(TakeScreenshot);
	ADDFUNC(Restart);
	ADDFUNC(Exit);
	ADDFUNC(SetForeground);
	ADDFUNC(ShowKeyboard);
}
