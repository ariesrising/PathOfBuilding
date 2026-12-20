// Path of Building mobile host
// A small SimpleGraphic-compatible runtime (SDL2 + OpenGL ES 3 + LuaJIT) so the
// unmodified Path of Building Lua code can run on Android.
//
// Behaviour follows PathOfBuildingCommunity/PathOfBuilding-SimpleGraphic
// (c) David Gowor, MIT licence. See android/README.md.
#pragma once

#include <SDL.h>
#include <string>
#include <vector>
#include <memory>
#include <mutex>
#include <atomic>
#include <functional>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
}

// ---------- logging ----------
void HostLog(const char* fmt, ...);

// ---------- textures ----------
enum TexFlags {
	TF_CLAMP = 1,
	TF_MIPMAP = 2,
	TF_NEAREST = 4,
	TF_ASYNC = 8,
};

struct Texture {
	std::string path;
	int flags = 0;
	unsigned int glId = 0;
	int width = 0, height = 0;          // 0 while loading
	std::atomic<int> status{0};         // 0 = queued, 1 = decoded (awaiting upload), 2 = ready, -1 = failed
	std::vector<unsigned char> pixels;  // RGBA8, filled by loader thread
	int pixW = 0, pixH = 0;
	int refs = 0;
};

struct Image {
	int w = 0, h = 0;
	std::vector<unsigned char> rgba;
};
bool LoadImageFile(const std::string& path, Image& out);

// ---------- renderer ----------
struct Font;

class Renderer {
public:
	bool Init();
	void Shutdown();

	void SetScreen(int width, int height, int fullHeight);
	int ScreenW() const { return screenW; }
	int ScreenH() const { return screenH; }
	float Scale() const;
	void SetAutoScale(float s) { autoScale = s; }
	void SetScaleOverridePercent(int p) { overridePercent = p; }
	int ScaleOverridePercent() const { return overridePercent; }

	void BeginFrame();
	void EndFrame();
	void SetClearColor(float r, float g, float b, float a);

	void SetDrawLayer(int layer, int subLayer);
	void SetDrawSubLayer(int subLayer);
	int GetDrawSubLayer() const;
	void SetViewport(int x, int y, int w, int h);
	void SetViewport();

	void SetDrawColor(const float* col);
	const float* DrawColor() const { return drawColor; }

	void DrawQuad(Texture* tex, const float* xy, const float* uv);
	void DrawString(float x, float y, int align, int height, int font, const char* str);
	int DrawStringWidth(int height, int font, const char* str);
	int DrawStringCursorIndex(int height, int font, const char* str, int curX, int curY);

	// textures
	Texture* AcquireTexture(const std::string& path, int flags);
	Texture* CreateTextureFromImage(Image&& img, int flags);
	void ReleaseTexture(Texture* tex);
	int AsyncCount();
	void PumpTextures(int budgetMs);
	void PurgeAll();

	// overlay drawing (used by the touch toolbar), in physical pixels
	void OverlayRect(float x, float y, float w, float h, const float* col);
	void OverlayText(float x, float y, int align, int height, const float* col, const char* str);

	Texture* white = nullptr;

private:
	struct Quad {
		Texture* tex;
		float col[4];
		float x[4], y[4], s[4], t[4];
	};
	struct Viewport { int x, y, w, h; bool operator!=(const Viewport& o) const { return x != o.x || y != o.y || w != o.w || h != o.h; } };
	struct Cmd { int kind; Viewport vp; Quad q; };  // kind 0 = viewport, 1 = quad
	struct Layer { int layer, subLayer; std::vector<Cmd> cmds; };

	Layer* cur = nullptr;
	std::vector<std::unique_ptr<Layer>> layers;
	Viewport curVp{0, 0, 0, 0};
	float drawColor[4] = {1, 1, 1, 1};
	float clearColor[4] = {0, 0, 0, 1};
	int screenW = 0, screenH = 0, fullH = 0;
	float autoScale = 1.0f;
	int overridePercent = 0;

	Font* fonts[7] = {};

	// GL state
	unsigned int prog = 0, vbo = 0, vao = 0;
	int uScreen = -1;
	int uTex[8] = {};
	struct Vtx { float x, y, u, v, r, g, b, a, tex; };
	std::vector<Vtx> verts;
	std::vector<Texture*> batchTex;
	void Flush();
	void Emit(const Quad& q, const Viewport& vp);
	Viewport batchVp{-1, -1, -1, -1};
	int shiftY = 0;

	// texture loading
	std::mutex texMutex;
	std::vector<Texture*> loadQueue;
	std::vector<Texture*> allTex;
	std::vector<unsigned int> deadGl;
	std::vector<SDL_Thread*> workers;
	SDL_cond* loadCond = nullptr;
	SDL_mutex* loadMutex = nullptr;
	std::atomic<bool> quitting{false};
	static int LoaderThread(void* self);
	void Upload(Texture* tex);

	friend struct Font;
};

extern Renderer* gRenderer;

// ---------- fonts ----------
enum { F_FIXED, F_VAR, F_VAR_BOLD, F_FONTIN_SC, F_FONTIN_SC_ITALIC, F_FONTIN, F_FONTIN_ITALIC };
enum { A_LEFT, A_CENTER, A_RIGHT, A_CENTER_X, A_RIGHT_X };
Font* LoadFont(Renderer* r, const std::string& dir, const char* name);
void FreeFont(Font* f);
void FontDraw(Font* f, Renderer* r, float x, float y, int align, int height, float* col, const std::u32string& str);
int FontStringWidth(Font* f, int height, const std::u32string& str);
int FontCursorIndex(Font* f, int height, const std::u32string& str, int curX, int curY);
std::u32string Utf8To32(const char* s, std::vector<size_t>* byteOffsets = nullptr);
int IsColorEscape(const char* s);
void ReadColorEscape(const char* s, int len, float* out);

// ---------- host (main.cpp) ----------
struct Host {
	std::string scriptPath;   // directory containing Launch.lua
	std::string userPath;     // writable directory for builds/settings
	std::string runtimePath;
	std::string workDir;
	SDL_Window* window = nullptr;
	int cursorX = 0, cursorY = 0;  // physical pixels
	bool keyDown[512] = {};
	bool restartFlag = false;
	bool didExit = false;
	std::string exitMsg;
	bool textInputActive = false;
	// sticky modifiers from the touch toolbar
	bool stickyCtrl = false, stickyShift = false, stickyAlt = false;
	bool rightClickMode = false;
	int viewShiftY = 0;  // physical px the scene is moved up so the on-screen keyboard doesn't cover the text box
	std::function<void()> requestRedraw;
};
extern Host gHost;

bool HostIsKeyDown(const char* name);
uint32_t HostTime();

// ---------- Lua API (api.cpp) ----------
void RegisterApi(lua_State* L, bool mainState);
void RegisterCommon(lua_State* L);  // shared by main and sub scripts
int PushCallback(lua_State* L, const char* name);
bool PCallMain(lua_State* L, int narg, int nret);
extern lua_State* gL;

// ---------- sub scripts (subscript.cpp) ----------
int LaunchSubScript(lua_State* L);
void AbortSubScript(lua_State* L, int id);
bool IsSubScriptRunning(int id);
void SubScriptsFrame(lua_State* L);
bool AnySubScripts();
void ShutdownSubScripts();

// ---------- http (http.cpp) ----------
struct HttpRequest {
	std::string url;
	std::string method = "GET";
	std::vector<std::string> headers;
	std::string body;
	bool hasBody = false;
	bool followRedirects = true;
	std::string userAgent;
	long timeoutSec = 60;
};
struct HttpResponse {
	int code = 0;
	std::string headers;
	std::string body;
	std::string redirectUrl;
	std::string error;
};
void HttpPerform(const HttpRequest& req, HttpResponse& resp);

// ---------- on-demand data (fetch.cpp) ----------
void FetchInit();
bool FetchEnsure(const std::string& path);
void FetchEnsurePattern(const std::string& dir, const std::string& pattern, int (*match)(const char*, const char*, int));
void RegisterFetch(lua_State* L);
void HostShowBusy(const char* msg);

// ---------- platform ----------
bool PlatformOpenURL(const char* url);
void PlatformSetTextInput(bool on);
