// Path of Building mobile host: image decoding (png/jpg/tga via stb_image, webp via libwebp)
#include "pob_host.h"

#include <cstdio>
#include <cstring>
#include <cctype>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_PSD
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#include "stb_image.h"

#include <webp/decode.h>

static bool ReadFile(const std::string& path, std::vector<unsigned char>& out)
{
	FILE* f = fopen(path.c_str(), "rb");
	if (!f) return false;
	fseek(f, 0, SEEK_END);
	long len = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (len <= 0) {
		fclose(f);
		return false;
	}
	out.resize((size_t)len);
	size_t got = fread(out.data(), 1, (size_t)len, f);
	fclose(f);
	return got == (size_t)len;
}

bool LoadImageFile(const std::string& path, Image& out)
{
	std::vector<unsigned char> data;
	if (!ReadFile(path, data) && !(FetchEnsure(path) && ReadFile(path, data))) {
		HostLog("Image not found: %s", path.c_str());
		return false;
	}
	bool isWebp = data.size() > 12 && memcmp(data.data(), "RIFF", 4) == 0 && memcmp(data.data() + 8, "WEBP", 4) == 0;
	if (isWebp) {
		int w = 0, h = 0;
		uint8_t* px = WebPDecodeRGBA(data.data(), data.size(), &w, &h);
		if (!px) {
			HostLog("WebP decode failed: %s", path.c_str());
			return false;
		}
		out.w = w;
		out.h = h;
		out.rgba.assign(px, px + (size_t)w * h * 4);
		WebPFree(px);
		return true;
	}
	int w, h, comp;
	unsigned char* px = stbi_load_from_memory(data.data(), (int)data.size(), &w, &h, &comp, 4);
	if (!px) {
		HostLog("Image decode failed: %s (%s)", path.c_str(), stbi_failure_reason());
		return false;
	}
	out.w = w;
	out.h = h;
	out.rgba.assign(px, px + (size_t)w * h * 4);
	stbi_image_free(px);
	return true;
}
