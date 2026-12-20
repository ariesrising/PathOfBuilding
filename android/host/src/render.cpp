// Path of Building mobile host: renderer (layers, batching, textures)
#include "pob_host.h"

#include <GLES3/gl3.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

Renderer* gRenderer = nullptr;

static const char* kVertSrc = R"(#version 300 es
uniform vec2 u_screen;
in vec2 a_pos;
in vec2 a_uv;
in vec4 a_col;
in float a_tex;
out vec2 v_uv;
out vec4 v_col;
flat out int v_tex;
void main() {
	v_uv = a_uv;
	v_col = a_col;
	v_tex = int(a_tex + 0.5);
	vec2 p = a_pos / u_screen;
	gl_Position = vec4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);
}
)";

static const char* kFragSrc = R"(#version 300 es
precision mediump float;
uniform sampler2D s_tex[8];
in vec2 v_uv;
in vec4 v_col;
flat in int v_tex;
out vec4 o_col;
void main() {
	vec4 c;
	if (v_tex == 0) c = texture(s_tex[0], v_uv);
	else if (v_tex == 1) c = texture(s_tex[1], v_uv);
	else if (v_tex == 2) c = texture(s_tex[2], v_uv);
	else if (v_tex == 3) c = texture(s_tex[3], v_uv);
	else if (v_tex == 4) c = texture(s_tex[4], v_uv);
	else if (v_tex == 5) c = texture(s_tex[5], v_uv);
	else if (v_tex == 6) c = texture(s_tex[6], v_uv);
	else c = texture(s_tex[7], v_uv);
	o_col = c * v_col;
}
)";

static GLuint Compile(GLenum type, const char* src)
{
	GLuint s = glCreateShader(type);
	glShaderSource(s, 1, &src, nullptr);
	glCompileShader(s);
	GLint ok = 0;
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[2048];
		glGetShaderInfoLog(s, sizeof(log), nullptr, log);
		HostLog("Shader compile error: %s", log);
	}
	return s;
}

bool Renderer::Init()
{
	GLuint vs = Compile(GL_VERTEX_SHADER, kVertSrc);
	GLuint fs = Compile(GL_FRAGMENT_SHADER, kFragSrc);
	prog = glCreateProgram();
	glAttachShader(prog, vs);
	glAttachShader(prog, fs);
	glBindAttribLocation(prog, 0, "a_pos");
	glBindAttribLocation(prog, 1, "a_uv");
	glBindAttribLocation(prog, 2, "a_col");
	glBindAttribLocation(prog, 3, "a_tex");
	glLinkProgram(prog);
	GLint ok = 0;
	glGetProgramiv(prog, GL_LINK_STATUS, &ok);
	if (!ok) {
		char log[2048];
		glGetProgramInfoLog(prog, sizeof(log), nullptr, log);
		HostLog("Program link error: %s", log);
		return false;
	}
	glDeleteShader(vs);
	glDeleteShader(fs);
	uScreen = glGetUniformLocation(prog, "u_screen");
	for (int i = 0; i < 8; i++) {
		char name[32];
		snprintf(name, sizeof(name), "s_tex[%d]", i);
		uTex[i] = glGetUniformLocation(prog, name);
	}
	glGenVertexArrays(1, &vao);
	glGenBuffers(1, &vbo);
	glBindVertexArray(vao);
	glBindBuffer(GL_ARRAY_BUFFER, vbo);
	glEnableVertexAttribArray(0);
	glEnableVertexAttribArray(1);
	glEnableVertexAttribArray(2);
	glEnableVertexAttribArray(3);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vtx), (void*)offsetof(Vtx, x));
	glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vtx), (void*)offsetof(Vtx, u));
	glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(Vtx), (void*)offsetof(Vtx, r));
	glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(Vtx), (void*)offsetof(Vtx, tex));
	glBindVertexArray(0);

	// 1x1 white texture for untextured draws
	Image w;
	w.w = w.h = 1;
	w.rgba = {255, 255, 255, 255};
	white = CreateTextureFromImage(std::move(w), TF_NEAREST);
	white->refs = 1 << 30;

	loadMutex = SDL_CreateMutex();
	loadCond = SDL_CreateCond();
	int nWorkers = std::max(1, std::min(4, SDL_GetCPUCount() - 1));
	for (int i = 0; i < nWorkers; i++) {
		workers.push_back(SDL_CreateThread(LoaderThread, "texload", this));
	}

	std::string fontDir = gHost.runtimePath + "/SimpleGraphic/Fonts/";
	fonts[F_FIXED] = LoadFont(this, fontDir, "Bitstream Vera Sans Mono");
	fonts[F_VAR] = LoadFont(this, fontDir, "Liberation Sans");
	fonts[F_VAR_BOLD] = LoadFont(this, fontDir, "Liberation Sans Bold");
	fonts[F_FONTIN_SC] = LoadFont(this, fontDir, "Fontin SmallCaps");
	fonts[F_FONTIN_SC_ITALIC] = LoadFont(this, fontDir, "Fontin SmallCaps Italic");
	fonts[F_FONTIN] = LoadFont(this, fontDir, "Fontin");
	fonts[F_FONTIN_ITALIC] = LoadFont(this, fontDir, "Fontin Italic");
	for (int i = 0; i < 7; i++) {
		if (!fonts[i]) {
			HostLog("Font %d failed to load", i);
			return false;
		}
	}
	return true;
}

void Renderer::Shutdown()
{
	quitting = true;
	SDL_LockMutex(loadMutex);
	SDL_CondBroadcast(loadCond);
	SDL_UnlockMutex(loadMutex);
	for (auto* t : workers) {
		SDL_WaitThread(t, nullptr);
	}
	workers.clear();
}

void Renderer::SetScreen(int width, int height, int fullHeight)
{
	screenW = width;
	screenH = height;
	fullH = fullHeight;
}

float Renderer::Scale() const
{
	if (overridePercent > 0) {
		return overridePercent / 100.0f;
	}
	return autoScale;
}

void Renderer::SetClearColor(float r, float g, float b, float a)
{
	clearColor[0] = r; clearColor[1] = g; clearColor[2] = b; clearColor[3] = a;
}

void Renderer::BeginFrame()
{
	layers.clear();
	cur = nullptr;
	curVp = {0, 0, screenW, screenH};
	drawColor[0] = drawColor[1] = drawColor[2] = drawColor[3] = 1.0f;
	SetDrawLayer(0, 0);
}

void Renderer::SetDrawLayer(int layer, int subLayer)
{
	if (cur && cur->layer == layer && cur->subLayer == subLayer) {
		return;
	}
	Layer* found = nullptr;
	for (auto& l : layers) {
		if (l->layer == layer && l->subLayer == subLayer) {
			found = l.get();
			break;
		}
	}
	if (!found) {
		layers.emplace_back(new Layer{layer, subLayer, {}});
		found = layers.back().get();
		found->cmds.reserve(256);
	}
	cur = found;
	Cmd c;
	c.kind = 0;
	c.vp = curVp;
	cur->cmds.push_back(c);
}

void Renderer::SetDrawSubLayer(int subLayer)
{
	SetDrawLayer(cur->layer, subLayer);
}

int Renderer::GetDrawSubLayer() const
{
	return cur ? cur->subLayer : 0;
}

void Renderer::SetViewport(int x, int y, int w, int h)
{
	if (h == 0) {
		w = screenW;
		h = screenH;
	}
	curVp = {x, y, w, h};
	Cmd c;
	c.kind = 0;
	c.vp = curVp;
	cur->cmds.push_back(c);
}

void Renderer::SetViewport()
{
	SetViewport(0, 0, screenW, screenH);
}

void Renderer::SetDrawColor(const float* col)
{
	memcpy(drawColor, col, sizeof(drawColor));
}

void Renderer::DrawQuad(Texture* tex, const float* xy, const float* uv)
{
	Cmd c;
	c.kind = 1;
	c.q.tex = tex ? tex : white;
	memcpy(c.q.col, drawColor, sizeof(drawColor));
	for (int i = 0; i < 4; i++) {
		c.q.x[i] = xy[i * 2];
		c.q.y[i] = xy[i * 2 + 1];
		c.q.s[i] = uv[i * 2];
		c.q.t[i] = uv[i * 2 + 1];
	}
	cur->cmds.push_back(c);
}

void Renderer::DrawString(float x, float y, int align, int height, int font, const char* str)
{
	if (font < 0 || font > 6) font = F_FIXED;
	std::u32string s = Utf8To32(str);
	FontDraw(fonts[font], this, x, y, align, height, drawColor, s);
}

int Renderer::DrawStringWidth(int height, int font, const char* str)
{
	if (font < 0 || font > 6) font = F_FIXED;
	return FontStringWidth(fonts[font], height, Utf8To32(str));
}

int Renderer::DrawStringCursorIndex(int height, int font, const char* str, int curX, int curY)
{
	if (font < 0 || font > 6) font = F_FIXED;
	std::vector<size_t> offsets;
	std::u32string s = Utf8To32(str, &offsets);
	int idx = FontCursorIndex(fonts[font], height, s, curX, curY);
	// Convert codepoint index back to a byte offset, as Lua strings are byte indexed
	if (idx < 0) idx = 0;
	if ((size_t)idx >= offsets.size()) return (int)strlen(str);
	return (int)offsets[idx];
}

void Renderer::Emit(const Quad& q, const Viewport& vp)
{
	Texture* tex = q.tex;
	if (tex->status != 2 || !tex->glId) {
		return;  // still loading or failed
	}
	// cull against viewport
	float minX = std::min(std::min(q.x[0], q.x[1]), std::min(q.x[2], q.x[3]));
	float maxX = std::max(std::max(q.x[0], q.x[1]), std::max(q.x[2], q.x[3]));
	float minY = std::min(std::min(q.y[0], q.y[1]), std::min(q.y[2], q.y[3]));
	float maxY = std::max(std::max(q.y[0], q.y[1]), std::max(q.y[2], q.y[3]));
	if (!(minX < vp.w && maxX > 0 && minY < vp.h && maxY > 0)) {
		return;
	}
	if (!verts.empty() && batchVp != vp) {
		Flush();
	}
	batchVp = vp;
	int slot = -1;
	for (size_t i = 0; i < batchTex.size(); i++) {
		if (batchTex[i] == tex) {
			slot = (int)i;
			break;
		}
	}
	if (slot < 0) {
		if (batchTex.size() == 8) {
			Flush();
		}
		batchTex.push_back(tex);
		slot = (int)batchTex.size() - 1;
	}
	static const int idx[6] = {0, 1, 2, 0, 2, 3};
	for (int k = 0; k < 6; k++) {
		int i = idx[k];
		Vtx v;
		v.x = q.x[i] + vp.x;
		v.y = q.y[i] + vp.y - shiftY;
		v.u = q.s[i];
		v.v = q.t[i];
		v.r = q.col[0]; v.g = q.col[1]; v.b = q.col[2]; v.a = q.col[3];
		v.tex = (float)slot;
		verts.push_back(v);
	}
}

void Renderer::Flush()
{
	if (verts.empty()) {
		batchTex.clear();
		return;
	}
	int sy = fullH - batchVp.h - (batchVp.y - shiftY);
	glScissor(batchVp.x, sy, std::max(0, batchVp.w), std::max(0, batchVp.h));
	for (int i = 0; i < 8; i++) {
		glActiveTexture(GL_TEXTURE0 + i);
		Texture* t = i < (int)batchTex.size() ? batchTex[i] : white;
		glBindTexture(GL_TEXTURE_2D, t->glId);
	}
	glActiveTexture(GL_TEXTURE0);
	glBindBuffer(GL_ARRAY_BUFFER, vbo);
	glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(Vtx), verts.data(), GL_STREAM_DRAW);
	glDrawArrays(GL_TRIANGLES, 0, (GLsizei)verts.size());
	verts.clear();
	batchTex.clear();
}

void Renderer::EndFrame()
{
	int winW = screenW;
	glViewport(0, 0, winW, fullH);
	glDisable(GL_SCISSOR_TEST);
	glClearColor(clearColor[0], clearColor[1], clearColor[2], clearColor[3]);
	glClear(GL_COLOR_BUFFER_BIT);
	glEnable(GL_SCISSOR_TEST);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glUseProgram(prog);
	glUniform2f(uScreen, (float)winW, (float)fullH);
	for (int i = 0; i < 8; i++) {
		glUniform1i(uTex[i], i);
	}
	glBindVertexArray(vao);

	shiftY = gHost.viewShiftY;
	std::vector<Layer*> sorted;
	for (auto& l : layers) sorted.push_back(l.get());
	std::stable_sort(sorted.begin(), sorted.end(), [](Layer* a, Layer* b) {
		if (a->layer != b->layer) return a->layer < b->layer;
		return a->subLayer < b->subLayer;
	});
	verts.clear();
	batchTex.clear();
	batchVp = {-1, -1, -1, -1};
	for (Layer* l : sorted) {
		Viewport vp{0, 0, screenW, screenH};
		for (auto& c : l->cmds) {
			if (c.kind == 0) {
				vp = c.vp;
			} else {
				Emit(c.q, vp);
			}
		}
	}
	Flush();
	shiftY = 0;
	glBindVertexArray(0);
	glDisable(GL_SCISSOR_TEST);
}

void Renderer::OverlayRect(float x, float y, float w, float h, const float* col)
{
	Quad q;
	q.tex = white;
	memcpy(q.col, col, sizeof(q.col));
	float xs[4] = {x, x + w, x + w, x};
	float ys[4] = {y, y, y + h, y + h};
	for (int i = 0; i < 4; i++) {
		q.x[i] = xs[i]; q.y[i] = ys[i]; q.s[i] = 0; q.t[i] = 0;
	}
	glEnable(GL_SCISSOR_TEST);
	glEnable(GL_BLEND);
	glUseProgram(prog);
	glBindVertexArray(vao);
	Emit(q, Viewport{0, 0, screenW, fullH});
	Flush();
	glBindVertexArray(0);
	glDisable(GL_SCISSOR_TEST);
}

void Renderer::OverlayText(float x, float y, int align, int height, const float* col, const char* str)
{
	// Render text through a throwaway layer so the font code can be reused
	auto saved = std::move(layers);
	Layer* savedCur = cur;
	Viewport savedVp = curVp;
	int savedH = screenH;
	screenH = fullH;
	layers.clear();
	cur = nullptr;
	curVp = {0, 0, screenW, fullH};
	float savedCol[4];
	memcpy(savedCol, drawColor, sizeof(savedCol));
	memcpy(drawColor, col, sizeof(drawColor));
	SetDrawLayer(0, 0);
	DrawString(x, y, align, height, F_VAR_BOLD, str);
	glEnable(GL_SCISSOR_TEST);
	glEnable(GL_BLEND);
	glUseProgram(prog);
	glBindVertexArray(vao);
	for (auto& c : cur->cmds) {
		if (c.kind == 1) Emit(c.q, Viewport{0, 0, screenW, fullH});
	}
	Flush();
	glBindVertexArray(0);
	glDisable(GL_SCISSOR_TEST);
	memcpy(drawColor, savedCol, sizeof(savedCol));
	layers = std::move(saved);
	cur = savedCur;
	curVp = savedVp;
	screenH = savedH;
}

// =========
// Textures
// =========

Texture* Renderer::AcquireTexture(const std::string& path, int flags)
{
	int keyFlags = flags & ~TF_ASYNC;
	for (Texture* t : allTex) {
		if (t->path == path && t->flags == keyFlags && t->status != -1) {
			t->refs++;
			return t;
		}
	}
	Texture* t = new Texture();
	t->path = path;
	t->flags = keyFlags;
	t->refs = 1;
	allTex.push_back(t);
	if (flags & TF_ASYNC) {
		SDL_LockMutex(loadMutex);
		loadQueue.push_back(t);
		SDL_CondSignal(loadCond);
		SDL_UnlockMutex(loadMutex);
	} else {
		Image img;
		if (LoadImageFile(path, img)) {
			t->pixW = img.w;
			t->pixH = img.h;
			t->pixels = std::move(img.rgba);
			Upload(t);
		} else {
			t->status = -1;
		}
	}
	return t;
}

Texture* Renderer::CreateTextureFromImage(Image&& img, int flags)
{
	Texture* t = new Texture();
	t->flags = flags;
	t->refs = 1;
	t->pixW = img.w;
	t->pixH = img.h;
	t->pixels = std::move(img.rgba);
	allTex.push_back(t);
	Upload(t);
	return t;
}

void Renderer::ReleaseTexture(Texture* tex)
{
	if (!tex) return;
	if (--tex->refs > 0) return;
	SDL_LockMutex(loadMutex);
	auto qi = std::find(loadQueue.begin(), loadQueue.end(), tex);
	bool inQueue = qi != loadQueue.end();
	if (inQueue) loadQueue.erase(qi);
	SDL_UnlockMutex(loadMutex);
	if (!inQueue && tex->status == 0) {
		// A worker is decoding it right now; leave it alone, it will be reaped later
		tex->refs = 0;
		return;
	}
	allTex.erase(std::remove(allTex.begin(), allTex.end(), tex), allTex.end());
	if (tex->glId) {
		GLuint id = tex->glId;
		glDeleteTextures(1, &id);
	}
	delete tex;
}

int Renderer::AsyncCount()
{
	int n = 0;
	for (Texture* t : allTex) {
		if (t->status == 0 || t->status == 1) n++;
	}
	return n;
}

int Renderer::LoaderThread(void* p)
{
	Renderer* r = (Renderer*)p;
	while (true) {
		SDL_LockMutex(r->loadMutex);
		while (r->loadQueue.empty() && !r->quitting) {
			SDL_CondWait(r->loadCond, r->loadMutex);
		}
		if (r->quitting) {
			SDL_UnlockMutex(r->loadMutex);
			return 0;
		}
		Texture* t = r->loadQueue.front();
		r->loadQueue.erase(r->loadQueue.begin());
		SDL_UnlockMutex(r->loadMutex);
		Image img;
		if (LoadImageFile(t->path, img)) {
			t->pixW = img.w;
			t->pixH = img.h;
			t->pixels = std::move(img.rgba);
			t->status = 1;
		} else {
			t->status = -1;
		}
	}
}

static void Downscale(std::vector<unsigned char>& px, int& w, int& h)
{
	int nw = std::max(1, w / 2), nh = std::max(1, h / 2);
	std::vector<unsigned char> out((size_t)nw * nh * 4);
	for (int y = 0; y < nh; y++) {
		for (int x = 0; x < nw; x++) {
			for (int c = 0; c < 4; c++) {
				int sum = 0;
				for (int dy = 0; dy < 2; dy++) {
					for (int dx = 0; dx < 2; dx++) {
						int sx = std::min(w - 1, x * 2 + dx), sy = std::min(h - 1, y * 2 + dy);
						sum += px[((size_t)sy * w + sx) * 4 + c];
					}
				}
				out[((size_t)y * nw + x) * 4 + c] = (unsigned char)(sum / 4);
			}
		}
	}
	px.swap(out);
	w = nw;
	h = nh;
}

void Renderer::Upload(Texture* t)
{
	static GLint maxSize = 0;
	if (!maxSize) glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxSize);
	int w = t->pixW, h = t->pixH;
	// Report the original size to Lua even if we have to shrink it for the GPU
	t->width = w;
	t->height = h;
	while (maxSize > 0 && (w > maxSize || h > maxSize)) {
		Downscale(t->pixels, w, h);
	}
	GLuint id;
	glGenTextures(1, &id);
	glBindTexture(GL_TEXTURE_2D, id);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, t->pixels.data());
	bool mip = (t->flags & TF_MIPMAP) != 0;
	bool nearest = (t->flags & TF_NEAREST) != 0;
	if (mip) glGenerateMipmap(GL_TEXTURE_2D);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, nearest ? GL_NEAREST : (mip ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR));
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, nearest ? GL_NEAREST : GL_LINEAR);
	GLint wrap = (t->flags & TF_CLAMP) ? GL_CLAMP_TO_EDGE : GL_REPEAT;
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
	t->glId = id;
	std::vector<unsigned char>().swap(t->pixels);
	t->status = 2;
}

void Renderer::PumpTextures(int budgetMs)
{
	uint32_t start = SDL_GetTicks();
	std::vector<Texture*> reap;
	for (size_t i = 0; i < allTex.size(); i++) {
		Texture* t = allTex[i];
		if (t->refs <= 0 && t->status != 0) {
			reap.push_back(t);
			continue;
		}
		if (t->status == 1) {
			Upload(t);
			if ((int)(SDL_GetTicks() - start) > budgetMs) break;
		}
	}
	for (Texture* t : reap) {
		t->refs = 1;
		ReleaseTexture(t);
	}
}

void Renderer::PurgeAll()
{
	// Called on script restart: textures stay cached, the new script reacquires them
}
