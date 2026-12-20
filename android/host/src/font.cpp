// Path of Building mobile host: bitmap fonts (.tgf + .tga), ported from
// SimpleGraphic's r_font.cpp (c) David Gowor, MIT licence.
#include "pob_host.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <algorithm>

struct Glyph {
	float tcLeft = 0, tcRight = 0, tcTop = 0, tcBottom = 0;
	int width = 0, spLeft = 0, spRight = 0;
};

struct FontHeight {
	Texture* tex = nullptr;
	int height = 0;
	int numGlyph = 0;
	Glyph glyphs[128];
	Glyph def;
	const Glyph& Get(char32_t ch) const {
		if (ch >= (char32_t)numGlyph) return def;
		return glyphs[ch];
	}
};

struct Font {
	std::vector<FontHeight*> heights;
	std::vector<int> heightMap;
	int maxHeight = 0;
};

static const float kColorEscape[10][3] = {
	{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 1.0f, 0.0f},
	{1.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f}, {0.7f, 0.7f, 0.7f}, {0.4f, 0.4f, 0.4f},
};

static bool IsHex(int c)
{
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

int IsColorEscape(const char* s)
{
	if (s[0] != '^') return 0;
	if (s[1] >= '0' && s[1] <= '9') return 2;
	if (s[1] == 'x' || s[1] == 'X') {
		for (int c = 0; c < 6; c++) {
			if (!IsHex((unsigned char)s[c + 2])) return 0;
		}
		return 8;
	}
	return 0;
}

static int HexVal(int c)
{
	if (c >= 'a') return c - 'a' + 10;
	if (c >= 'A') return c - 'A' + 10;
	return c - '0';
}

void ReadColorEscape(const char* s, int len, float* out)
{
	if (len == 2) {
		memcpy(out, kColorEscape[s[1] - '0'], sizeof(float) * 3);
	} else if (len == 8) {
		out[0] = ((HexVal(s[2]) << 4) | HexVal(s[3])) / 255.0f;
		out[1] = ((HexVal(s[4]) << 4) | HexVal(s[5])) / 255.0f;
		out[2] = ((HexVal(s[6]) << 4) | HexVal(s[7])) / 255.0f;
	}
}

static int IsColorEscape32(const char32_t* s, size_t n)
{
	if (n < 2 || s[0] != U'^') return 0;
	if (s[1] >= U'0' && s[1] <= U'9') return 2;
	if (n >= 8 && (s[1] == U'x' || s[1] == U'X')) {
		for (int c = 0; c < 6; c++) {
			if (s[c + 2] > 127 || !IsHex((int)s[c + 2])) return 0;
		}
		return 8;
	}
	return 0;
}

static void ReadColorEscape32(const char32_t* s, int len, float* out)
{
	char buf[9] = {};
	for (int i = 0; i < len; i++) buf[i] = (char)s[i];
	ReadColorEscape(buf, len, out);
}

std::u32string Utf8To32(const char* s, std::vector<size_t>* offsets)
{
	std::u32string out;
	const unsigned char* p = (const unsigned char*)s;
	const unsigned char* start = p;
	while (*p) {
		size_t off = p - start;
		char32_t cp;
		unsigned char c = *p;
		int extra = 0;
		if (c < 0x80) { cp = c; }
		else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; extra = 1; }
		else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; extra = 2; }
		else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; extra = 3; }
		else { cp = 0xFFFD; }
		p++;
		for (int i = 0; i < extra; i++) {
			if ((*p & 0xC0) != 0x80) { cp = 0xFFFD; break; }
			cp = (cp << 6) | (*p & 0x3F);
			p++;
		}
		out.push_back(cp);
		if (offsets) offsets->push_back(off);
	}
	if (offsets) offsets->push_back(p - start);
	return out;
}

Font* LoadFont(Renderer* r, const std::string& dir, const char* name)
{
	std::string base = dir + name;
	std::ifstream tgf(base + ".tgf");
	if (!tgf) {
		HostLog("font \"%s\" not found", name);
		return nullptr;
	}
	Font* f = new Font();
	FontHeight* fh = nullptr;
	std::string line;
	while (std::getline(tgf, line)) {
		unsigned h, x, y, w;
		int sl, sr;
		if (sscanf(line.c_str(), "HEIGHT %u;", &h) == 1) {
			fh = new FontHeight();
			f->heights.push_back(fh);
			char num[16];
			snprintf(num, sizeof(num), ".%u.tga", h);
			fh->tex = r->AcquireTexture(base + num, 0);
			fh->height = (int)h;
			f->maxHeight = std::max(f->maxHeight, (int)h);
		} else if (fh && sscanf(line.c_str(), "GLYPH %u %u %u %d %d;", &x, &y, &w, &sl, &sr) == 5) {
			if (fh->numGlyph >= 128) continue;
			Glyph& g = fh->glyphs[fh->numGlyph++];
			float tw = (float)fh->tex->width, th = (float)fh->tex->height;
			if (tw <= 0) tw = 1;
			if (th <= 0) th = 1;
			g.tcLeft = x / tw;
			g.tcRight = (x + w) / tw;
			g.tcTop = y / th;
			g.tcBottom = (y + fh->height) / th;
			g.width = (int)w;
			g.spLeft = sl;
			g.spRight = sr;
		}
	}
	if (f->heights.empty()) {
		delete f;
		return nullptr;
	}
	f->heightMap.assign(f->maxHeight + 1, 0);
	int n = (int)f->heights.size();
	for (int i = 0; i < n; i++) {
		int gh = f->heights[i]->height;
		for (int hh = gh; hh <= f->maxHeight; hh++) f->heightMap[hh] = i;
		if (i > 0) {
			int belowH = f->heights[i - 1]->height;
			int lim = (gh - belowH - 1) / 2;
			for (int b = 0; b < lim; b++) f->heightMap[gh - b - 1] = i;
		}
	}
	return f;
}

void FreeFont(Font* f)
{
	for (auto* fh : f->heights) delete fh;
	delete f;
}

static int FindHeightIdx(Font* f, int height)
{
	if (height > f->maxHeight) return (int)f->heights.size() - 1;
	if (height < 0) return 0;
	return f->heightMap[height];
}

struct SmallFont { FontHeight* fh; int yPad; };
static const int kTofuReduction = 3;

static SmallFont FindSmaller(Font* f, int height, int idx, int reduction)
{
	SmallFont ret{f->heights[idx], 0};
	for (int i = idx - 1; i >= 0; --i) {
		int diff = height - f->heights[i]->height;
		if (diff >= reduction) {
			ret.fh = f->heights[i];
			ret.yPad = (int)std::ceil(diff / 2.0f);
			break;
		}
	}
	return ret;
}

static std::u32string Tofu(char32_t cp)
{
	char buf[32];
	snprintf(buf, sizeof(buf), "[U+%04X]", (unsigned)cp);
	std::u32string r;
	for (char* p = buf; *p; p++) r.push_back((char32_t)*p);
	return r;
}

static int Measure(const FontHeight* fh, char32_t cp)
{
	const Glyph& g = fh->Get(cp);
	return g.width + g.spLeft + g.spRight;
}

static int LineWidth(Font* f, FontHeight* fh, const char32_t* s, size_t n, int height, float scale)
{
	int idx = (int)(std::find(f->heights.begin(), f->heights.end(), fh) - f->heights.begin());
	SmallFont tofu = FindSmaller(f, height, idx, kTofuReduction);
	float width = 0;
	for (size_t i = 0; i < n;) {
		char32_t ch = s[i];
		int esc = IsColorEscape32(s + i, n - i);
		if (esc) {
			i += esc;
		} else if (ch >= (char32_t)fh->numGlyph) {
			for (char32_t c : Tofu(ch)) {
				width += Measure(tofu.fh, c);
				width = std::ceil(width);
			}
			++i;
		} else if (ch == U'\t') {
			width += Measure(fh, U' ') * 4 * scale;
			width = std::ceil(width);
			++i;
		} else {
			width += Measure(fh, ch) * scale;
			width = std::ceil(width);
			++i;
		}
	}
	return (int)width;
}

int FontStringWidth(Font* f, int height, const std::u32string& str)
{
	FontHeight* fh = f->heights[FindHeightIdx(f, height)];
	float scale = (float)height / fh->height;
	int maxW = 0;
	size_t start = 0;
	while (start <= str.size()) {
		size_t end = str.find(U'\n', start);
		if (end == std::u32string::npos) end = str.size();
		if (end > start) {
			maxW = std::max(maxW, LineWidth(f, fh, str.data() + start, end - start, height, scale));
		}
		if (end == str.size()) break;
		start = end + 1;
	}
	return maxW;
}

static size_t LineCursor(Font* f, FontHeight* fh, const char32_t* s, size_t n, int height, float scale, int curX)
{
	int idx = (int)(std::find(f->heights.begin(), f->heights.end(), fh) - f->heights.begin());
	SmallFont tofu = FindSmaller(f, height, idx, kTofuReduction);
	float x = 0;
	size_t i = 0;
	while (i < n && s[i] != U'\n') {
		int esc = IsColorEscape32(s + i, n - i);
		if (esc) {
			i += esc;
		} else if (s[i] >= (char32_t)fh->numGlyph) {
			for (char32_t c : Tofu(s[i])) {
				x += Measure(tofu.fh, c);
				x = std::ceil(x);
				if (curX <= x) return i;
			}
			++i;
		} else if (s[i] == U'\t') {
			float full = Measure(fh, U' ') * 4.0f * scale;
			float half = std::ceil(full / 2.0f);
			x += half;
			x = std::ceil(x);
			if (curX <= x) break;
			x += full - half;
			x = std::ceil(x);
			if (curX <= x) break;
			++i;
		} else {
			x += Measure(fh, s[i]) * scale;
			x = std::ceil(x);
			if (curX <= x) break;
			++i;
		}
	}
	return i;
}

int FontCursorIndex(Font* f, int height, const std::u32string& str, int curX, int curY)
{
	FontHeight* fh = f->heights[FindHeightIdx(f, height)];
	float scale = (float)height / fh->height;
	int lastIndex = 0;
	int lineY = height;
	size_t start = 0;
	while (start < str.size()) {
		size_t end = str.find(U'\n', start);
		if (end == std::u32string::npos) end = str.size();
		lastIndex = (int)LineCursor(f, fh, str.data() + start, end - start, height, scale, curX);
		if (curY <= lineY) break;
		if (end == str.size()) break;
		start = end + 1;
		lineY += height;
	}
	return (int)start + lastIndex;
}

static void DrawLine(Font* f, Renderer* r, float px, float py, int align, int height, float* col, const char32_t* s, size_t n)
{
	if (py >= r->ScreenH() || py <= -height) {
		// Only process colour codes
		for (size_t i = 0; i < n;) {
			int esc = IsColorEscape32(s + i, n - i);
			if (esc) {
				ReadColorEscape32(s + i, esc, col);
				col[3] = 1.0f;
				i += esc;
			} else {
				i++;
			}
		}
		return;
	}
	int idx = FindHeightIdx(f, height);
	FontHeight* fh = f->heights[idx];
	float scale = (float)height / fh->height;
	SmallFont tofu = FindSmaller(f, height, idx, kTofuReduction);

	float x = px;
	float y = std::floor(py);
	if (align != A_LEFT) {
		float width = (float)LineWidth(f, fh, s, n, height, scale);
		switch (align) {
		case A_CENTER: x = std::floor((r->ScreenW() - width) / 2.0f + px); break;
		case A_RIGHT: x = std::floor(r->ScreenW() - width - px); break;
		case A_CENTER_X: x = std::floor(px - width / 2.0f); break;
		case A_RIGHT_X: x = std::floor(px - width); break;
		}
	}
	x = std::round(x);

	auto drawCp = [&](FontHeight* gfh, int gh, float gscale, int yShift, char32_t cp) {
		float cy = y + yShift;
		const Glyph& g = gfh->Get(cp);
		x += g.spLeft * gscale;
		if (g.width) {
			float w = g.width * gscale;
			if (x + w >= 0 && x < r->ScreenW()) {
				float xy[8] = {x, cy, x + w, cy, x + w, cy + gh, x, cy + gh};
				float uv[8] = {g.tcLeft, g.tcTop, g.tcRight, g.tcTop, g.tcRight, g.tcBottom, g.tcLeft, g.tcBottom};
				r->DrawQuad(gfh->tex, xy, uv);
			}
			x += w;
		}
		x += g.spRight * gscale;
		x = std::ceil(x);
	};

	for (size_t i = 0; i < n;) {
		char32_t ch = s[i];
		if (ch >= (char32_t)fh->numGlyph) {
			for (char32_t c : Tofu(ch)) drawCp(tofu.fh, tofu.fh->height, 1.0f, tofu.yPad, c);
			i++;
			continue;
		}
		int esc = IsColorEscape32(s + i, n - i);
		if (esc) {
			ReadColorEscape32(s + i, esc, col);
			col[3] = 1.0f;
			i += esc;
			continue;
		}
		if (ch == U'\t') {
			x += (Measure(fh, U' ') << 2) * scale;
			i++;
			continue;
		}
		drawCp(fh, height, scale, 0, ch);
		i++;
	}
}

void FontDraw(Font* f, Renderer* r, float x, float y, int align, int height, float* col, const std::u32string& str)
{
	if (str.empty()) return;
	size_t start = 0;
	float py = y;
	while (start <= str.size()) {
		size_t end = str.find(U'\n', start);
		if (end == std::u32string::npos) end = str.size();
		if (end > start) {
			DrawLine(f, r, x, py, align, height, col, str.data() + start, end - start);
		}
		py += height;
		if (end == str.size()) break;
		start = end + 1;
	}
}
