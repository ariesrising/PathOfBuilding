// Path of Building mobile host: on-demand data files.
//
// To keep the APK small, older passive tree versions and the timeless jewel tables are
// left out of the package. remote_manifest.txt lists them; the first time PoB opens one,
// the host downloads it from GitHub into the script folder and carries on.
#include "pob_host.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sys/stat.h>
#include <unistd.h>

static std::map<std::string, long long> gRemote;   // relative path -> size
static std::vector<std::string> gBaseUrls;          // each ends with '/'
static std::mutex gFetchMutex;
static SDL_threadID gMainThread = 0;

void FetchInit()
{
	gMainThread = SDL_ThreadID();
	std::ifstream in(gHost.scriptPath + "/remote_manifest.txt");
	if (!in) return;
	std::string line;
	while (std::getline(in, line)) {
		if (line.empty()) continue;
		if (line.rfind("#base ", 0) == 0) {
			gBaseUrls.push_back(line.substr(6));
			continue;
		}
		if (line[0] == '#') continue;
		size_t tab = line.find('\t');
		std::string rel = tab == std::string::npos ? line : line.substr(0, tab);
		long long size = tab == std::string::npos ? 0 : atoll(line.c_str() + tab + 1);
		gRemote[rel] = size;
	}
	HostLog("Remote data manifest: %zu files, %zu sources", gRemote.size(), gBaseUrls.size());
}

static std::string Normalize(const std::string& path)
{
	std::string full = path;
	if (full.empty()) return full;
	if (full[0] != '/') full = gHost.workDir + "/" + full;
	// collapse "//", "/./" and "dir/../"
	std::vector<std::string> parts;
	size_t st = 0;
	while (st <= full.size()) {
		size_t e = full.find('/', st);
		if (e == std::string::npos) e = full.size();
		std::string p = full.substr(st, e - st);
		if (p.empty() || p == ".") {
		} else if (p == "..") {
			if (!parts.empty()) parts.pop_back();
		} else {
			parts.push_back(p);
		}
		st = e + 1;
	}
	std::string out;
	for (auto& p : parts) out += "/" + p;
	return out;
}

static std::string RelToScript(const std::string& path)
{
	std::string n = Normalize(path);
	std::string base = Normalize(gHost.scriptPath) + "/";
	if (n.compare(0, base.size(), base) != 0) return "";
	return n.substr(base.size());
}

static void MakeParents(const std::string& file)
{
	for (size_t i = 1; i < file.size(); i++) {
		if (file[i] == '/') {
			std::string d = file.substr(0, i);
			mkdir(d.c_str(), 0775);
		}
	}
}

void HostShowBusy(const char* msg);

static bool Download(const std::string& rel)
{
	std::string dest = gHost.scriptPath + "/" + rel;
	struct stat st;
	if (stat(dest.c_str(), &st) == 0) return true;
	if (SDL_ThreadID() == gMainThread) {
		std::string m = "Downloading game data...\n" + rel;
		HostShowBusy(m.c_str());
	}
	for (auto& base : gBaseUrls) {
		HttpRequest req;
		// encode spaces; other characters in PoB's data paths are URL safe
		std::string url = base;
		for (char c : rel) {
			if (c == ' ') url += "%20"; else url += c;
		}
		req.url = url;
		req.timeoutSec = 120;
		HttpResponse resp;
		HttpPerform(req, resp);
		if (resp.code == 200 && !resp.body.empty()) {
			MakeParents(dest);
			std::string tmp = dest + ".part-download";
			FILE* f = fopen(tmp.c_str(), "wb");
			if (!f) return false;
			fwrite(resp.body.data(), 1, resp.body.size(), f);
			fclose(f);
			rename(tmp.c_str(), dest.c_str());
			HostLog("Fetched %s (%zu bytes)", rel.c_str(), resp.body.size());
			return true;
		}
		HostLog("Fetch failed for %s: HTTP %d %s", url.c_str(), resp.code, resp.error.c_str());
	}
	return false;
}

// Make sure a file exists locally, downloading it if it is a known remote file.
bool FetchEnsure(const std::string& path)
{
	if (gRemote.empty()) return false;
	std::string rel = RelToScript(path);
	if (rel.empty() || !gRemote.count(rel)) return false;
	std::lock_guard<std::mutex> lk(gFetchMutex);
	return Download(rel);
}

// Fetch every remote file in a directory whose name matches a pattern (for NewFileSearch).
void FetchEnsurePattern(const std::string& dir, const std::string& pattern, int (*match)(const char*, const char*, int))
{
	if (gRemote.empty()) return;
	std::string relDir = RelToScript(dir + "/x");
	if (relDir.empty() && Normalize(dir) != Normalize(gHost.scriptPath)) return;
	relDir = relDir.substr(0, relDir.size() - 1);  // strip "x"
	std::vector<std::string> todo;
	for (auto& kv : gRemote) {
		if (kv.first.compare(0, relDir.size(), relDir) != 0) continue;
		std::string name = kv.first.substr(relDir.size());
		if (name.find('/') != std::string::npos) continue;
		if (match(pattern.c_str(), name.c_str(), 0) == 0) todo.push_back(kv.first);
	}
	if (todo.empty()) return;
	std::lock_guard<std::mutex> lk(gFetchMutex);
	for (auto& rel : todo) Download(rel);
}

// Lua: __MobileFetch(path) -> boolean
static int l_MobileFetch(lua_State* L)
{
	lua_pushboolean(L, FetchEnsure(luaL_checkstring(L, 1)));
	return 1;
}

void RegisterFetch(lua_State* L)
{
	lua_pushcfunction(L, l_MobileFetch);
	lua_setglobal(L, "__MobileFetch");
	// Retry io.open and require() after fetching a missing data file
	static const char* glue = R"(
local rawOpen = io.open
io.open = function(path, mode)
	local f, err, code = rawOpen(path, mode)
	if not f and type(path) == "string" and (mode == nil or not mode:find("[wa+]")) and __MobileFetch(path) then
		return rawOpen(path, mode)
	end
	return f, err, code
end
local loaders = package.loaders or package.searchers
table.insert(loaders, function(name)
	local rel = name:gsub("%.", "/")
	for _, pat in ipairs({ "?.lua", "lua/?.lua" }) do
		local file = (pat:gsub("%?", rel))
		if __MobileFetch(file) then
			local fn, err = loadfile(file)
			if fn then return fn end
			return err
		end
	end
	return "\n\tno remote file for '" .. name .. "'"
end)
)";
	if (luaL_dostring(L, glue) != 0) {
		HostLog("fetch glue error: %s", lua_tostring(L, -1));
		lua_pop(L, 1);
	}
}
