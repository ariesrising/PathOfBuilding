// Path of Building mobile host: entry point, main loop, input and touch toolbar
#include "pob_host.h"

#include <GLES3/gl3.h>
#include <cmath>
#include <cstdarg>
#include <cstring>
#include <map>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __ANDROID__
#include <android/log.h>
#endif

Host gHost;

void HostLog(const char* fmt, ...)
{
	char buf[8192];
	va_list va;
	va_start(va, fmt);
	vsnprintf(buf, sizeof(buf), fmt, va);
	va_end(va);
#ifdef __ANDROID__
	__android_log_print(ANDROID_LOG_INFO, "PathOfBuilding", "%s", buf);
#else
	fprintf(stderr, "%s\n", buf);
#endif
}

static uint64_t gStartTicks = 0;
uint32_t HostTime()
{
	return (uint32_t)(SDL_GetTicks64() - gStartTicks);
}

#ifdef __ANDROID__
bool AndroidOpenURL(const char* url);  // http.cpp
#endif

bool PlatformOpenURL(const char* url)
{
#ifdef __ANDROID__
	if (AndroidOpenURL(url)) return true;
#endif
	return SDL_OpenURL(url) == 0;
}

// ===========
// Input state
// ===========

static std::map<std::string, bool> gKeyState;
static bool gWantKeyboard = false;
static char gSwallowText = 0;  // a soft keyboard sends key + text for the same letter
static uint32_t gLastTouchTime = 0;

void PlatformSetTextInput(bool on)
{
	gWantKeyboard = on;
}

bool HostIsKeyDown(const char* name)
{
	std::string n = name;
	for (auto& c : n) c = (char)toupper((unsigned char)c);
	if (n == "CTRL" && gHost.stickyCtrl) return true;
	if (n == "SHIFT" && gHost.stickyShift) return true;
	if (n == "ALT" && gHost.stickyAlt) return true;
	auto it = gKeyState.find(n);
	return it != gKeyState.end() && it->second;
}

static void CallKey(const char* cb, const std::string& key, bool dbl)
{
	if (!gL || gHost.didExit) return;
	int extra = PushCallback(gL, cb);
	if (extra < 0) return;
	lua_pushstring(gL, key.c_str());
	lua_pushboolean(gL, dbl);
	PCallMain(gL, extra + 2, 0);
}

static void KeyDown(const std::string& key, bool dbl = false)
{
	std::string up = key;
	for (auto& c : up) c = (char)toupper((unsigned char)c);
	gKeyState[up] = true;
	CallKey("OnKeyDown", key, dbl);
}

static void KeyUp(const std::string& key)
{
	std::string up = key;
	for (auto& c : up) c = (char)toupper((unsigned char)c);
	gKeyState[up] = false;
	CallKey("OnKeyUp", key, false);
}

static void CharInput(const std::string& ch)
{
	if (!gL || gHost.didExit) return;
	int extra = PushCallback(gL, "OnChar");
	if (extra < 0) return;
	lua_pushstring(gL, ch.c_str());
	PCallMain(gL, extra + 1, 0);
}

// After a synthetic key press (toolbar or touch) the one-shot modifiers are released
static void ReleaseStickyModifiers()
{
	gHost.stickyCtrl = gHost.stickyShift = gHost.stickyAlt = false;
}

static const char* SdlKeyName(SDL_Keycode k)
{
	switch (k) {
	case SDLK_BACKSPACE: return "BACK";
	case SDLK_TAB: return "TAB";
	case SDLK_RETURN: case SDLK_KP_ENTER: return "RETURN";
	case SDLK_ESCAPE: case SDLK_AC_BACK: return "ESCAPE";
	case SDLK_LSHIFT: case SDLK_RSHIFT: return "SHIFT";
	case SDLK_LCTRL: case SDLK_RCTRL: return "CTRL";
	case SDLK_LALT: case SDLK_RALT: return "ALT";
	case SDLK_PAUSE: return "PAUSE";
	case SDLK_PAGEUP: return "PAGEUP";
	case SDLK_PAGEDOWN: return "PAGEDOWN";
	case SDLK_END: return "END";
	case SDLK_HOME: return "HOME";
	case SDLK_PRINTSCREEN: return "PRINTSCREEN";
	case SDLK_INSERT: return "INSERT";
	case SDLK_DELETE: return "DELETE";
	case SDLK_UP: return "UP";
	case SDLK_DOWN: return "DOWN";
	case SDLK_LEFT: return "LEFT";
	case SDLK_RIGHT: return "RIGHT";
	case SDLK_F1: return "F1"; case SDLK_F2: return "F2"; case SDLK_F3: return "F3"; case SDLK_F4: return "F4";
	case SDLK_F5: return "F5"; case SDLK_F6: return "F6"; case SDLK_F7: return "F7"; case SDLK_F8: return "F8";
	case SDLK_F9: return "F9"; case SDLK_F10: return "F10"; case SDLK_F11: return "F11"; case SDLK_F12: return "F12";
	case SDLK_NUMLOCKCLEAR: return "NUMLOCK";
	case SDLK_SCROLLLOCK: return "SCROLLLOCK";
	default: return nullptr;
	}
}

static std::string KeyString(SDL_Keycode k)
{
	if (const char* n = SdlKeyName(k)) return n;
	if (k >= 32 && k < 127) return std::string(1, (char)k);
	return "";
}

// ==============
// Touch toolbar
// ==============

struct ToolButton {
	const char* label;
	int id;
};
enum { TB_KEYBOARD, TB_CTRL, TB_SHIFT, TB_ALT, TB_RCLICK, TB_ESC, TB_TAB, TB_UNDO, TB_REDO, TB_COPY, TB_PASTE, TB_ZOOMIN, TB_ZOOMOUT, TB_HIDE };
static const ToolButton kButtons[] = {
	{"Keys", TB_KEYBOARD}, {"Ctrl", TB_CTRL}, {"Shift", TB_SHIFT}, {"Alt", TB_ALT}, {"R-Click", TB_RCLICK},
	{"Esc", TB_ESC}, {"Tab", TB_TAB}, {"Undo", TB_UNDO}, {"Redo", TB_REDO}, {"Copy", TB_COPY}, {"Paste", TB_PASTE},
	{"Zoom+", TB_ZOOMIN}, {"Zoom-", TB_ZOOMOUT}, {"Hide", TB_HIDE},
};
static const int kNumButtons = sizeof(kButtons) / sizeof(kButtons[0]);

static bool gTouchDevice = false;   // true once a real touch has been seen (or on Android)
static bool gToolbarShown = true;
static int gToolbarH = 0;            // physical px
static int gWinW = 0, gWinH = 0;     // drawable size
static float gDensity = 1.0f;        // physical px per dp
static int gPressedButton = -1;

static bool ButtonActive(int id)
{
	switch (id) {
	case TB_KEYBOARD: return SDL_IsScreenKeyboardShown(gHost.window) || SDL_IsTextInputActive();
	case TB_CTRL: return gHost.stickyCtrl;
	case TB_SHIFT: return gHost.stickyShift;
	case TB_ALT: return gHost.stickyAlt;
	case TB_RCLICK: return gHost.rightClickMode;
	default: return false;
	}
}

static void ChordKey(const char* key, bool ctrl, bool shift = false)
{
	bool sc = gHost.stickyCtrl, ss = gHost.stickyShift;
	gHost.stickyCtrl = ctrl;
	gHost.stickyShift = shift;
	KeyDown(key);
	KeyUp(key);
	gHost.stickyCtrl = sc;
	gHost.stickyShift = ss;
}

static void Wheel(bool up)
{
	const char* k = up ? "WHEELUP" : "WHEELDOWN";
	KeyDown(k);
	KeyUp(k);
}

static void PressButton(int id)
{
	switch (id) {
	case TB_KEYBOARD:
		if (SDL_IsTextInputActive()) { SDL_StopTextInput(); gWantKeyboard = false; }
		else { SDL_StartTextInput(); gWantKeyboard = true; }
		break;
	case TB_CTRL: gHost.stickyCtrl = !gHost.stickyCtrl; break;
	case TB_SHIFT: gHost.stickyShift = !gHost.stickyShift; break;
	case TB_ALT: gHost.stickyAlt = !gHost.stickyAlt; break;
	case TB_RCLICK: gHost.rightClickMode = !gHost.rightClickMode; break;
	case TB_ESC: KeyDown("ESCAPE"); KeyUp("ESCAPE"); ReleaseStickyModifiers(); break;
	case TB_TAB: KeyDown("TAB"); KeyUp("TAB"); ReleaseStickyModifiers(); break;
	case TB_UNDO: ChordKey("z", true); break;
	case TB_REDO: ChordKey("y", true); break;
	case TB_COPY: ChordKey("c", true); break;
	case TB_PASTE: ChordKey("v", true); break;
	case TB_ZOOMIN: Wheel(true); break;
	case TB_ZOOMOUT: Wheel(false); break;
	case TB_HIDE: gToolbarShown = false; break;
	}
}

static int ToolbarTop()
{
	return gWinH - gToolbarH;
}

static int ButtonAt(float x, float y)
{
	if (!gToolbarShown || y < ToolbarTop()) return -1;
	float bw = (float)gWinW / kNumButtons;
	int i = (int)(x / bw);
	return i >= 0 && i < kNumButtons ? i : -1;
}

// Small tab to bring the toolbar back once hidden
static bool InShowTab(float x, float y)
{
	float tw = 90 * gDensity, th = 26 * gDensity;
	return !gToolbarShown && x > gWinW - tw && y > gWinH - th;
}

static void DrawToolbar()
{
	if (!gTouchDevice || gToolbarH == 0) return;
	const float bg[4] = {0.08f, 0.08f, 0.08f, 0.96f};
	const float edge[4] = {0.35f, 0.3f, 0.2f, 1.0f};
	const float btn[4] = {0.18f, 0.18f, 0.18f, 1.0f};
	const float btnOn[4] = {0.55f, 0.42f, 0.12f, 1.0f};
	const float btnDown[4] = {0.35f, 0.35f, 0.35f, 1.0f};
	const float txt[4] = {0.9f, 0.9f, 0.9f, 1.0f};
	int textH = (int)(12 * gDensity);
	textH = std::max(10, (textH + 1) & ~1);
	if (!gToolbarShown) {
		float tw = 90 * gDensity, th = 26 * gDensity;
		gRenderer->OverlayRect(gWinW - tw, gWinH - th, tw, th, bg);
		gRenderer->OverlayText(gWinW - tw / 2, gWinH - th + (th - textH) / 2, A_CENTER_X, textH, txt, "Tools");
		return;
	}
	float top = (float)ToolbarTop();
	gRenderer->OverlayRect(0, top, (float)gWinW, (float)gToolbarH, bg);
	gRenderer->OverlayRect(0, top, (float)gWinW, std::max(1.0f, gDensity), edge);
	float bw = (float)gWinW / kNumButtons;
	float pad = 3 * gDensity;
	for (int i = 0; i < kNumButtons; i++) {
		const float* c = ButtonActive(kButtons[i].id) ? btnOn : (gPressedButton == i ? btnDown : btn);
		gRenderer->OverlayRect(i * bw + pad, top + pad + gDensity, bw - pad * 2, gToolbarH - pad * 2 - gDensity, c);
		gRenderer->OverlayText(i * bw + bw / 2, top + (gToolbarH - textH) / 2.0f, A_CENTER_X, textH, txt, kButtons[i].label);
	}
}

// ==============
// Touch handling
// ==============

struct Finger {
	float x, y;
	float sx, sy;
	uint32_t start;
};
static std::map<SDL_FingerID, Finger> gFingers;
enum TouchMode { TM_NONE, TM_PENDING, TM_HOVER, TM_DRAG, TM_GESTURE, TM_DONE, TM_TOOLBAR };
static TouchMode gTouchMode = TM_NONE;
static uint32_t gLastTapTime = 0;
static float gLastTapX = -1000, gLastTapY = -1000;
static float gGestureDist = 0, gGestureCy = 0;
static float gGestureAccumScroll = 0, gGestureAccumZoom = 0;
// Synthetic button releases are delayed by one frame so a tap is seen as press then release
static std::vector<std::string> gPendingKeyUps;
static const char* gDragButton = "LEFTBUTTON";

static void SetCursorPhys(float x, float y)
{
	gHost.cursorX = (int)x;
	gHost.cursorY = (int)(y + gHost.viewShiftY);
}

static float gLastTapScreenY = 0;  // where the user last touched, in screen pixels

// Move the scene up while the on-screen keyboard is open if the text box being typed
// into is in the lower part of the screen
static void UpdateViewShift()
{
	int shift = 0;
	if (gTouchDevice && SDL_IsScreenKeyboardShown(gHost.window)) {
		float target = gWinH * 0.30f;
		float y = gLastTapScreenY + gHost.viewShiftY;  // scene coordinate of the tapped point
		if (y > gWinH * 0.42f) shift = (int)(y - target);
	}
	if (shift != gHost.viewShiftY) {
		gHost.cursorY += shift - gHost.viewShiftY;
		gHost.viewShiftY = shift;
	}
}

static void Centroid(float& cx, float& cy, float& dist)
{
	cx = cy = 0;
	int n = 0;
	for (auto& kv : gFingers) { cx += kv.second.x; cy += kv.second.y; n++; }
	if (n) { cx /= n; cy /= n; }
	dist = 0;
	if (n >= 2) {
		auto it = gFingers.begin();
		Finger a = it->second;
		++it;
		Finger b = it->second;
		dist = std::hypot(a.x - b.x, a.y - b.y);
	}
}

static void BeginGesture()
{
	if (gTouchMode == TM_DRAG) {
		KeyUp(gDragButton);
	}
	gTouchMode = TM_GESTURE;
	float cx, cy;
	Centroid(cx, cy, gGestureDist);
	gGestureCy = cy;
	gGestureAccumScroll = gGestureAccumZoom = 0;
	SetCursorPhys(cx, cy);
}

static void HandleFingerDown(const SDL_TouchFingerEvent& e)
{
	gTouchDevice = true;
	gLastTouchTime = SDL_GetTicks();
	float x = e.x * gWinW, y = e.y * gWinH;
	if (gFingers.empty()) {
		int b = ButtonAt(x, y);
		if (b >= 0 || InShowTab(x, y)) {
			gTouchMode = TM_TOOLBAR;
			gPressedButton = b;
			gFingers[e.fingerId] = {x, y, x, y, SDL_GetTicks()};
			if (b < 0) gToolbarShown = true;
			return;
		}
	}
	gFingers[e.fingerId] = {x, y, x, y, SDL_GetTicks()};
	if (gTouchMode == TM_TOOLBAR) return;
	if (!SDL_IsScreenKeyboardShown(gHost.window)) gLastTapScreenY = y;
	if (gFingers.size() == 1) {
		gTouchMode = TM_PENDING;
		SetCursorPhys(x, y);
	} else if (gFingers.size() == 2 && gTouchMode != TM_DONE) {
		BeginGesture();
	}
}

static void HandleFingerMotion(const SDL_TouchFingerEvent& e)
{
	auto it = gFingers.find(e.fingerId);
	if (it == gFingers.end()) return;
	float x = e.x * gWinW, y = e.y * gWinH;
	it->second.x = x;
	it->second.y = y;
	float slop = 10 * gDensity;
	switch (gTouchMode) {
	case TM_PENDING:
	case TM_HOVER:
		if (std::hypot(x - it->second.sx, y - it->second.sy) > slop) {
			// start a drag from where the finger went down
			gDragButton = gHost.rightClickMode ? "RIGHTBUTTON" : "LEFTBUTTON";
			gHost.rightClickMode = false;
			if (gTouchMode == TM_PENDING) SetCursorPhys(it->second.sx, it->second.sy);
			KeyDown(gDragButton);
			gTouchMode = TM_DRAG;
			SetCursorPhys(x, y);
		}
		break;
	case TM_DRAG:
		SetCursorPhys(x, y);
		break;
	case TM_GESTURE: {
		float cx, cy, dist;
		Centroid(cx, cy, dist);
		SetCursorPhys(cx, cy);
		float step = 28 * gDensity;
		gGestureAccumScroll += cy - gGestureCy;
		gGestureCy = cy;
		while (gGestureAccumScroll > step) { Wheel(true); gGestureAccumScroll -= step; }
		while (gGestureAccumScroll < -step) { Wheel(false); gGestureAccumScroll += step; }
		if (gGestureDist > 1 && dist > 1) {
			gGestureAccumZoom += std::log(dist / gGestureDist);
			gGestureDist = dist;
			const float zstep = 0.12f;
			while (gGestureAccumZoom > zstep) { Wheel(true); gGestureAccumZoom -= zstep; }
			while (gGestureAccumZoom < -zstep) { Wheel(false); gGestureAccumZoom += zstep; }
		}
		break;
	}
	case TM_TOOLBAR: {
		int b = ButtonAt(x, y);
		gPressedButton = b;
		break;
	}
	default:
		break;
	}
}

static void HandleFingerUp(const SDL_TouchFingerEvent& e)
{
	auto it = gFingers.find(e.fingerId);
	if (it == gFingers.end()) return;
	float x = e.x * gWinW, y = e.y * gWinH;
	gFingers.erase(it);
	gLastTouchTime = SDL_GetTicks();
	switch (gTouchMode) {
	case TM_TOOLBAR:
		if (gFingers.empty()) {
			int b = ButtonAt(x, y);
			if (b >= 0 && b == gPressedButton) PressButton(kButtons[b].id);
			gPressedButton = -1;
			gTouchMode = TM_NONE;
		}
		return;
	case TM_PENDING: {
		// a tap: click at the finger position
		SetCursorPhys(x, y);
		uint32_t now = SDL_GetTicks();
		bool dbl = now - gLastTapTime < 400 && std::hypot(x - gLastTapX, y - gLastTapY) < 30 * gDensity;
		const char* btn = gHost.rightClickMode ? "RIGHTBUTTON" : "LEFTBUTTON";
		gHost.rightClickMode = false;
		KeyDown(btn, dbl);
		gPendingKeyUps.push_back(btn);
		gLastTapTime = dbl ? 0 : now;
		gLastTapX = x;
		gLastTapY = y;
		break;
	}
	case TM_DRAG:
		SetCursorPhys(x, y);
		KeyUp(gDragButton);
		ReleaseStickyModifiers();
		break;
	default:
		break;
	}
	if (gFingers.empty()) {
		gTouchMode = TM_NONE;
	} else if (gTouchMode == TM_GESTURE && gFingers.size() < 2) {
		gTouchMode = TM_DONE;  // ignore the remaining finger until it lifts
	}
}

static void UpdateLongPress()
{
	if (gTouchMode == TM_PENDING && gFingers.size() == 1) {
		auto& f = gFingers.begin()->second;
		if (SDL_GetTicks() - f.start > 450) {
			// long press: just hover so the tooltip shows, without clicking
			gTouchMode = TM_HOVER;
		}
	}
}

// =========
// Main loop
// =========

static void ComputeLayout()
{
	SDL_GL_GetDrawableSize(gHost.window, &gWinW, &gWinH);
	gToolbarH = (gTouchDevice && gToolbarShown) ? (int)(34 * gDensity) : 0;
	int usableH = gWinH - gToolbarH;
	gRenderer->SetScreen(gWinW, usableH, gWinH);
	// Path of Building's layout needs roughly 1280x720 logical pixels; scale to fit the shorter side
	float s = std::min(usableH / 720.0f, gWinW / 1280.0f);
	if (!gTouchDevice) s = 1.0f;
	s = std::max(1.0f, std::floor(s * 4.0f) / 4.0f);
	gRenderer->SetAutoScale(s);
}

static bool ScriptInit(const std::string& launchFile, int argc, char** argv)
{
	gHost.restartFlag = false;
	gHost.didExit = false;
	lua_State* L = luaL_newstate();
	gL = L;
	RegisterApi(L, true);
	chdir(gHost.scriptPath.c_str());
	gHost.workDir = gHost.scriptPath;
	if (luaL_loadfile(L, launchFile.c_str()) != 0) {
		gHost.exitMsg = std::string("Error loading Launch.lua:\n") + lua_tostring(L, -1);
		gHost.didExit = true;
		return false;
	}
	lua_createtable(L, argc, 1);
	lua_pushstring(L, launchFile.c_str());
	lua_rawseti(L, -2, 0);
	for (int i = 1; i < argc; i++) {
		lua_pushstring(L, argv[i]);
		lua_rawseti(L, -2, i);
	}
	lua_setglobal(L, "arg");
	if (!PCallMain(L, 0, 0)) return false;
	if (!gHost.didExit && !gHost.restartFlag) {
		int extra = PushCallback(L, "OnInit");
		if (extra >= 0) PCallMain(L, extra, 0);
	}
	return true;
}

static void ScriptShutdown()
{
	if (!gL) return;
	int extra = PushCallback(gL, "OnExit");
	if (extra >= 0) PCallMain(gL, extra, 0);
	ShutdownSubScripts();
	lua_close(gL);
	gL = nullptr;
}

static bool FileExists(const std::string& p)
{
	struct stat st;
	return stat(p.c_str(), &st) == 0;
}

static void ShowFatal(const std::string& msg)
{
	HostLog("%s", msg.c_str());
	SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Path of Building", msg.c_str(), gHost.window);
}

void HostShowBusy(const char* msg)
{
	if (!gRenderer || !gHost.window) return;
	glViewport(0, 0, gWinW, gWinH);
	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	const float panel[4] = {0.1f, 0.1f, 0.1f, 1.0f};
	const float txt[4] = {1, 1, 1, 1};
	int h = (int)(14 * gDensity);
	h = std::max(14, (h + 1) & ~1);
	gRenderer->OverlayRect(gWinW * 0.15f, gWinH * 0.4f, gWinW * 0.7f, h * 3.0f, panel);
	gRenderer->OverlayText(gWinW / 2.0f, gWinH * 0.4f + h * 0.5f, A_CENTER_X, h, txt, msg);
	SDL_GL_SwapWindow(gHost.window);
}

static void DrawErrorScreen()
{
	gRenderer->BeginFrame();
	float col[4] = {1, 1, 1, 1};
	gRenderer->SetDrawColor(col);
	int h = (int)(16 * std::max(1.0f, gRenderer->Scale()));
	h = (h + 1) & ~1;
	gRenderer->DrawString(20, 20, A_LEFT, h, F_FIXED, gHost.exitMsg.c_str());
	gRenderer->EndFrame();
}

extern "C" int main(int argc, char** argv)
{
	gStartTicks = SDL_GetTicks64();
	SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
	SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
	SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
	SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
	SDL_SetHint(SDL_HINT_RETURN_KEY_HIDES_IME, "0");
	if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0) {
		HostLog("SDL_Init failed: %s", SDL_GetError());
		return 1;
	}

	// ---- paths ----
#ifdef __ANDROID__
	gTouchDevice = true;
	const char* internal = SDL_AndroidGetInternalStoragePath();
	gHost.scriptPath = std::string(internal) + "/pob";
	gHost.runtimePath = gHost.scriptPath;
	const char* ext = SDL_AndroidGetExternalStoragePath();
	gHost.userPath = ext ? ext : internal;
#else
	const char* env = getenv("POB_SCRIPT_PATH");
	gHost.scriptPath = env ? env : ".";
	char buf[4096];
	if (realpath(gHost.scriptPath.c_str(), buf)) gHost.scriptPath = buf;
	gHost.runtimePath = gHost.scriptPath;
	const char* up = getenv("POB_USER_PATH");
	gHost.userPath = up ? up : (std::string(getenv("HOME") ? getenv("HOME") : "/tmp") + "/.local/share");
	if (getenv("POB_TOUCH")) gTouchDevice = true;
#endif
	if (getenv("POB_RUNTIME_PATH")) gHost.runtimePath = getenv("POB_RUNTIME_PATH");
	std::string launchFile = gHost.scriptPath + "/Launch.lua";
	if (!FileExists(launchFile)) {
		ShowFatal("Path of Building files are missing:\n" + launchFile);
		return 1;
	}

	// ---- window / GL ----
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
	SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
	SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
	Uint32 wflags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;
#ifdef __ANDROID__
	wflags |= SDL_WINDOW_FULLSCREEN;
	int initW = 0, initH = 0;
#else
	int initW = getenv("POB_WIN_W") ? atoi(getenv("POB_WIN_W")) : 1600;
	int initH = getenv("POB_WIN_H") ? atoi(getenv("POB_WIN_H")) : 900;
#endif
	gHost.window = SDL_CreateWindow("Path of Building", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, initW, initH, wflags);
	if (!gHost.window) {
		ShowFatal(std::string("Could not create window: ") + SDL_GetError());
		return 1;
	}
	SDL_GLContext ctx = SDL_GL_CreateContext(gHost.window);
	if (!ctx) {
		ShowFatal(std::string("Could not create OpenGL ES 3 context: ") + SDL_GetError());
		return 1;
	}
	SDL_GL_SetSwapInterval(1);

	float ddpi = 160, hdpi, vdpi;
	if (SDL_GetDisplayDPI(0, &ddpi, &hdpi, &vdpi) == 0 && ddpi > 0) {
		gDensity = std::max(1.0f, ddpi / 160.0f);
	}
	if (getenv("POB_DENSITY")) gDensity = (float)atof(getenv("POB_DENSITY"));
#ifndef __ANDROID__
	if (!getenv("POB_DENSITY")) gDensity = 1.0f;
#endif

	gRenderer = new Renderer();
	if (!gRenderer->Init()) {
		ShowFatal("Renderer initialisation failed");
		return 1;
	}
	ComputeLayout();
	FetchInit();
	if (gTouchDevice) SDL_StopTextInput(); else SDL_StartTextInput();

	ScriptInit(launchFile, argc, argv);

	bool running = true;
	bool shownError = false;
	int screenshotFrame = getenv("POB_SCREENSHOT_FRAME") ? atoi(getenv("POB_SCREENSHOT_FRAME")) : -1;
	int frameNo = 0;
	std::vector<std::string> autoKeys;
	if (const char* ak = getenv("POB_AUTOTAP")) {
		// test hook: "x,y;x,y" taps in logical coordinates, one per 30 frames after frame 60
		std::string s = ak;
		size_t st = 0;
		while (st < s.size()) {
			size_t e = s.find(';', st);
			if (e == std::string::npos) e = s.size();
			autoKeys.push_back(s.substr(st, e - st));
			st = e + 1;
		}
	}
	bool appActive = true;
	while (running) {
		// release synthetic buttons from the previous frame's taps
		if (!gPendingKeyUps.empty()) {
			auto ups = gPendingKeyUps;
			gPendingKeyUps.clear();
			for (auto& k : ups) KeyUp(k);
			ReleaseStickyModifiers();
		}
		SDL_Event e;
		bool gotEvent = false;
		while (SDL_PollEvent(&e)) {
			gotEvent = true;
			switch (e.type) {
			case SDL_QUIT: {
				bool canExit = true;
				if (gL && !gHost.didExit) {
					int extra = PushCallback(gL, "CanExit");
					if (extra >= 0) {
						if (PCallMain(gL, extra, 1)) {
							canExit = lua_toboolean(gL, -1) != 0;
							lua_pop(gL, 1);
						}
					}
				}
				if (canExit) running = false;
				break;
			}
			case SDL_APP_WILLENTERBACKGROUND:
				appActive = false;
				break;
			case SDL_APP_DIDENTERFOREGROUND:
				appActive = true;
				break;
			case SDL_WINDOWEVENT:
				if (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || e.window.event == SDL_WINDOWEVENT_RESIZED) {
					ComputeLayout();
				}
				break;
			case SDL_KEYDOWN: {
				std::string k = KeyString(e.key.keysym.sym);
				if (k.empty()) break;
				if (e.key.keysym.sym == SDLK_AC_BACK && !gL) { running = false; break; }
				if (k.size() == 1 && (gHost.stickyCtrl || gHost.stickyAlt)) gSwallowText = k[0];
				KeyDown(k);
				if (k.size() == 1) ReleaseStickyModifiers();
				break;
			}
			case SDL_KEYUP: {
				std::string k = KeyString(e.key.keysym.sym);
				if (!k.empty()) KeyUp(k);
				break;
			}
			case SDL_TEXTINPUT: {
				if (gSwallowText && strlen(e.text.text) == 1 && tolower((unsigned char)e.text.text[0]) == gSwallowText) {
					gSwallowText = 0;
					break;
				}
				gSwallowText = 0;
				// With a toolbar modifier held, letters act as shortcuts (Ctrl+V etc.)
				if ((gHost.stickyCtrl || gHost.stickyAlt) && strlen(e.text.text) == 1) {
					std::string k(1, (char)tolower((unsigned char)e.text.text[0]));
					KeyDown(k);
					KeyUp(k);
					ReleaseStickyModifiers();
					break;
				}
				std::vector<size_t> offs;
				std::u32string cps = Utf8To32(e.text.text, &offs);
				for (size_t i = 0; i < cps.size(); i++) {
					CharInput(std::string(e.text.text + offs[i], offs[i + 1] - offs[i]));
				}
				break;
			}
			case SDL_MOUSEMOTION:
				if (e.motion.which == SDL_TOUCH_MOUSEID) break;
				{
					int ww, wh;
					SDL_GetWindowSize(gHost.window, &ww, &wh);
					SetCursorPhys(e.motion.x * (float)gWinW / ww, e.motion.y * (float)gWinH / wh);
				}
				break;
			case SDL_MOUSEBUTTONDOWN:
			case SDL_MOUSEBUTTONUP: {
				if (e.button.which == SDL_TOUCH_MOUSEID) break;
				int ww, wh;
				SDL_GetWindowSize(gHost.window, &ww, &wh);
				float px = e.button.x * (float)gWinW / ww, py = e.button.y * (float)gWinH / wh;
				if (gTouchDevice && (ButtonAt(px, py) >= 0 || InShowTab(px, py))) {
					if (e.type == SDL_MOUSEBUTTONUP) {
						int b = ButtonAt(px, py);
						if (b >= 0) PressButton(kButtons[b].id); else gToolbarShown = true;
						ComputeLayout();
					}
					break;
				}
				SetCursorPhys(px, py);
				const char* name = nullptr;
				switch (e.button.button) {
				case SDL_BUTTON_LEFT: name = gHost.rightClickMode ? "RIGHTBUTTON" : "LEFTBUTTON"; break;
				case SDL_BUTTON_MIDDLE: name = "MIDDLEBUTTON"; break;
				case SDL_BUTTON_RIGHT: name = "RIGHTBUTTON"; break;
				case SDL_BUTTON_X1: name = "MOUSE4"; break;
				case SDL_BUTTON_X2: name = "MOUSE5"; break;
				}
				if (!name) break;
				if (e.type == SDL_MOUSEBUTTONDOWN) {
					KeyDown(name, e.button.clicks >= 2);
				} else {
					KeyUp(name);
					if (e.button.button == SDL_BUTTON_LEFT) gHost.rightClickMode = false;
				}
				break;
			}
			case SDL_MOUSEWHEEL:
				if (e.wheel.which == SDL_TOUCH_MOUSEID) break;
				if (e.wheel.y > 0) Wheel(true);
				else if (e.wheel.y < 0) Wheel(false);
				break;
			case SDL_FINGERDOWN: {
				bool wasShown = gToolbarShown, wasTouch = gTouchDevice;
				HandleFingerDown(e.tfinger);
				if (wasShown != gToolbarShown || wasTouch != gTouchDevice) ComputeLayout();
				break;
			}
			case SDL_FINGERMOTION:
				HandleFingerMotion(e.tfinger);
				break;
			case SDL_FINGERUP: {
				bool wasShown = gToolbarShown;
				HandleFingerUp(e.tfinger);
				if (wasShown != gToolbarShown) ComputeLayout();
				break;
			}
			}
		}
		UpdateLongPress();

		if (!appActive) {
			SDL_Delay(100);
			continue;
		}

		// test hook for automated runs
		if (!autoKeys.empty() && frameNo >= 60 && (frameNo - 60) % 30 == 0) {
			size_t idx = (frameNo - 60) / 30;
			if (idx < autoKeys.size()) {
				const std::string& a = autoKeys[idx];
				float s = gRenderer->Scale();
				if (a.rfind("key:", 0) == 0) {
					KeyDown(a.substr(4));
					gPendingKeyUps.push_back(a.substr(4));
				} else if (a.rfind("text:", 0) == 0) {
					CharInput(a.substr(5));
				} else {
					float x, y;
					if (sscanf(a.c_str(), "%f,%f", &x, &y) == 2) {
						SetCursorPhys(x * s, y * s);
						KeyDown("LEFTBUTTON");
						gPendingKeyUps.push_back("LEFTBUTTON");
					}
				}
			}
		}

		if (gL && !gHost.didExit) {
			gRenderer->PumpTextures(8);
			SubScriptsFrame(gL);
			gRenderer->BeginFrame();
			int extra = PushCallback(gL, "OnFrame");
			if (extra >= 0) PCallMain(gL, extra, 0);
			gRenderer->EndFrame();
		}
		if (gHost.didExit) {
			if (!gHost.exitMsg.empty()) {
				if (!shownError) {
					HostLog("%s", gHost.exitMsg.c_str());
					shownError = true;
				}
				DrawErrorScreen();
			} else {
				running = false;
			}
		}
		DrawToolbar();
		SDL_GL_SwapWindow(gHost.window);
		frameNo++;

		if (screenshotFrame >= 0 && frameNo == screenshotFrame) {
			std::vector<unsigned char> px((size_t)gWinW * gWinH * 4);
			glReadPixels(0, 0, gWinW, gWinH, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
			const char* out = getenv("POB_SCREENSHOT_FILE") ? getenv("POB_SCREENSHOT_FILE") : "/tmp/pob.ppm";
			FILE* f = fopen(out, "wb");
			if (f) {
				fprintf(f, "P6\n%d %d\n255\n", gWinW, gWinH);
				for (int y = gWinH - 1; y >= 0; y--) {
					for (int x = 0; x < gWinW; x++) fwrite(&px[((size_t)y * gWinW + x) * 4], 1, 3, f);
				}
				fclose(f);
			}
			if (getenv("POB_EXIT_AFTER_SCREENSHOT")) running = false;
		}

		UpdateViewShift();
		// keep the on-screen keyboard in step with the focused text box
		if (gTouchDevice && gWantKeyboard != (SDL_IsTextInputActive() == SDL_TRUE)) {
			if (gWantKeyboard) SDL_StartTextInput(); else SDL_StopTextInput();
		}

		if (gHost.restartFlag) {
			ScriptShutdown();
			ScriptInit(launchFile, argc, argv);
		}
		(void)gotEvent;
	}

	ScriptShutdown();
	gRenderer->Shutdown();
	SDL_GL_DeleteContext(ctx);
	SDL_DestroyWindow(gHost.window);
	SDL_Quit();
	return 0;
}
