// Path of Building mobile host: HTTP for the lcurl shim.
// Android: java.net.HttpURLConnection through JNI (system TLS and certificates).
// Desktop test build: libcurl.
#include "pob_host.h"

#include <cstring>

#ifdef __ANDROID__
#include <jni.h>

// Finds NativeBridge. Threads not created by Java use the system class loader, so fall back to
// the activity's loader. Returns a local reference, or nullptr.
static jclass FindBridgeClass(JNIEnv* env)
{
	jclass cls = env->FindClass("org/pathofbuilding/mobile/NativeBridge");
	if (cls) return cls;
	env->ExceptionClear();
	jobject activity = (jobject)SDL_AndroidGetActivity();
	jclass actCls = env->GetObjectClass(activity);
	jmethodID getLoader = env->GetMethodID(actCls, "getClassLoader", "()Ljava/lang/ClassLoader;");
	jobject loader = env->CallObjectMethod(activity, getLoader);
	jclass loaderCls = env->FindClass("java/lang/ClassLoader");
	jmethodID loadClass = env->GetMethodID(loaderCls, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
	jstring name = env->NewStringUTF("org.pathofbuilding.mobile.NativeBridge");
	cls = (jclass)env->CallObjectMethod(loader, loadClass, name);
	env->DeleteLocalRef(name);
	env->DeleteLocalRef(loaderCls);
	env->DeleteLocalRef(loader);
	env->DeleteLocalRef(actCls);
	env->DeleteLocalRef(activity);
	if (!cls || env->ExceptionCheck()) {
		env->ExceptionClear();
		return nullptr;
	}
	return cls;
}

bool AndroidOpenURL(const char* url)
{
	JNIEnv* env = (JNIEnv*)SDL_AndroidGetJNIEnv();
	if (!env) return false;
	jclass cls = FindBridgeClass(env);
	if (!cls) return false;
	jmethodID mid = env->GetStaticMethodID(cls, "openUrl", "(Landroid/app/Activity;Ljava/lang/String;)Z");
	bool ok = false;
	if (mid) {
		jobject activity = (jobject)SDL_AndroidGetActivity();
		jstring jurl = env->NewStringUTF(url);
		ok = env->CallStaticBooleanMethod(cls, mid, activity, jurl);
		env->DeleteLocalRef(jurl);
		env->DeleteLocalRef(activity);
	}
	if (env->ExceptionCheck()) {
		env->ExceptionClear();
		ok = false;
	}
	env->DeleteLocalRef(cls);
	return ok;
}

void HttpPerform(const HttpRequest& req, HttpResponse& resp)
{
	JNIEnv* env = (JNIEnv*)SDL_AndroidGetJNIEnv();
	if (!env) {
		resp.error = "No JNI environment";
		return;
	}
	jclass cls = FindBridgeClass(env);
	if (!cls) {
		resp.error = "NativeBridge class not found";
		return;
	}
	jmethodID mid = env->GetStaticMethodID(cls, "httpRequest",
		"(Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;[BZLjava/lang/String;I)[Ljava/lang/Object;");
	if (!mid) {
		env->ExceptionClear();
		resp.error = "httpRequest method not found";
		return;
	}
	jstring jurl = env->NewStringUTF(req.url.c_str());
	jstring jmethod = env->NewStringUTF(req.method.c_str());
	jclass strCls = env->FindClass("java/lang/String");
	jobjectArray jheaders = env->NewObjectArray((jsize)req.headers.size(), strCls, nullptr);
	for (size_t i = 0; i < req.headers.size(); i++) {
		jstring h = env->NewStringUTF(req.headers[i].c_str());
		env->SetObjectArrayElement(jheaders, (jsize)i, h);
		env->DeleteLocalRef(h);
	}
	jbyteArray jbody = nullptr;
	if (req.hasBody) {
		jbody = env->NewByteArray((jsize)req.body.size());
		env->SetByteArrayRegion(jbody, 0, (jsize)req.body.size(), (const jbyte*)req.body.data());
	}
	jstring jua = env->NewStringUTF(req.userAgent.c_str());
	jobjectArray result = (jobjectArray)env->CallStaticObjectMethod(cls, mid, jurl, jmethod, jheaders, jbody,
		(jboolean)req.followRedirects, jua, (jint)req.timeoutSec);
	if (env->ExceptionCheck()) {
		env->ExceptionClear();
		resp.error = "Java exception during request";
	} else if (result) {
		// [Integer code, String headers, byte[] body, String redirect, String error]
		jobject jcode = env->GetObjectArrayElement(result, 0);
		jclass intCls = env->FindClass("java/lang/Integer");
		jmethodID intValue = env->GetMethodID(intCls, "intValue", "()I");
		resp.code = jcode ? env->CallIntMethod(jcode, intValue) : 0;
		auto getStr = [&](int idx, std::string& out) {
			jstring s = (jstring)env->GetObjectArrayElement(result, idx);
			if (s) {
				const char* c = env->GetStringUTFChars(s, nullptr);
				out = c;
				env->ReleaseStringUTFChars(s, c);
				env->DeleteLocalRef(s);
			}
		};
		getStr(1, resp.headers);
		jbyteArray b = (jbyteArray)env->GetObjectArrayElement(result, 2);
		if (b) {
			jsize len = env->GetArrayLength(b);
			resp.body.resize((size_t)len);
			if (len) env->GetByteArrayRegion(b, 0, len, (jbyte*)&resp.body[0]);
			env->DeleteLocalRef(b);
		}
		getStr(3, resp.redirectUrl);
		getStr(4, resp.error);
		if (jcode) env->DeleteLocalRef(jcode);
		env->DeleteLocalRef(intCls);
		env->DeleteLocalRef(result);
	}
	env->DeleteLocalRef(jurl);
	env->DeleteLocalRef(jmethod);
	env->DeleteLocalRef(jheaders);
	env->DeleteLocalRef(strCls);
	if (jbody) env->DeleteLocalRef(jbody);
	env->DeleteLocalRef(jua);
	env->DeleteLocalRef(cls);
}

#else
#include <curl/curl.h>

static size_t WriteCb(char* p, size_t s, size_t n, void* ud)
{
	((std::string*)ud)->append(p, s * n);
	return s * n;
}

void HttpPerform(const HttpRequest& req, HttpResponse& resp)
{
	CURL* c = curl_easy_init();
	curl_slist* hl = nullptr;
	for (auto& h : req.headers) hl = curl_slist_append(hl, h.c_str());
	curl_easy_setopt(c, CURLOPT_URL, req.url.c_str());
	if (hl) curl_easy_setopt(c, CURLOPT_HTTPHEADER, hl);
	curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
	curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, req.followRedirects ? 1L : 0L);
	curl_easy_setopt(c, CURLOPT_TIMEOUT, req.timeoutSec);
	if (!req.userAgent.empty()) curl_easy_setopt(c, CURLOPT_USERAGENT, req.userAgent.c_str());
	if (req.hasBody) {
		curl_easy_setopt(c, CURLOPT_POSTFIELDS, req.body.data());
		curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, (long)req.body.size());
	}
	if (req.method != "GET" && req.method != "POST") curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, req.method.c_str());
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, WriteCb);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, &resp.body);
	curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, WriteCb);
	curl_easy_setopt(c, CURLOPT_HEADERDATA, &resp.headers);
	CURLcode rc = curl_easy_perform(c);
	if (rc != CURLE_OK) {
		resp.error = curl_easy_strerror(rc);
	}
	long code = 0;
	curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
	resp.code = (int)code;
	char* redir = nullptr;
	curl_easy_getinfo(c, CURLINFO_REDIRECT_URL, &redir);
	if (redir) resp.redirectUrl = redir;
	curl_slist_free_all(hl);
	curl_easy_cleanup(c);
}
#endif

// Lua binding: pobhttp.request{ url=, method=, headers={...}, body=, follow=, useragent=, timeout= }
// returns { code=, headers=, body=, redirect=, error= }
static int l_request(lua_State* L)
{
	luaL_checktype(L, 1, LUA_TTABLE);
	HttpRequest req;
	lua_getfield(L, 1, "url");
	req.url = luaL_checkstring(L, -1);
	lua_pop(L, 1);
	lua_getfield(L, 1, "method");
	if (lua_isstring(L, -1)) req.method = lua_tostring(L, -1);
	lua_pop(L, 1);
	lua_getfield(L, 1, "headers");
	if (lua_istable(L, -1)) {
		int n = (int)lua_objlen(L, -1);
		for (int i = 1; i <= n; i++) {
			lua_rawgeti(L, -1, i);
			if (lua_isstring(L, -1)) req.headers.push_back(lua_tostring(L, -1));
			lua_pop(L, 1);
		}
	}
	lua_pop(L, 1);
	lua_getfield(L, 1, "body");
	if (lua_isstring(L, -1)) {
		size_t len;
		const char* b = lua_tolstring(L, -1, &len);
		req.body.assign(b, len);
		req.hasBody = true;
	}
	lua_pop(L, 1);
	lua_getfield(L, 1, "follow");
	req.followRedirects = lua_isnil(L, -1) ? true : lua_toboolean(L, -1) != 0;
	lua_pop(L, 1);
	lua_getfield(L, 1, "useragent");
	if (lua_isstring(L, -1)) req.userAgent = lua_tostring(L, -1);
	lua_pop(L, 1);
	lua_getfield(L, 1, "timeout");
	if (lua_isnumber(L, -1)) req.timeoutSec = (long)lua_tonumber(L, -1);
	lua_pop(L, 1);

	HttpResponse resp;
	HttpPerform(req, resp);

	lua_newtable(L);
	lua_pushinteger(L, resp.code);
	lua_setfield(L, -2, "code");
	lua_pushlstring(L, resp.headers.data(), resp.headers.size());
	lua_setfield(L, -2, "headers");
	lua_pushlstring(L, resp.body.data(), resp.body.size());
	lua_setfield(L, -2, "body");
	if (!resp.redirectUrl.empty()) {
		lua_pushstring(L, resp.redirectUrl.c_str());
		lua_setfield(L, -2, "redirect");
	}
	if (!resp.error.empty()) {
		lua_pushstring(L, resp.error.c_str());
		lua_setfield(L, -2, "error");
	}
	return 1;
}

int luaopen_pobhttp(lua_State* L)
{
	lua_newtable(L);
	lua_pushcfunction(L, l_request);
	lua_setfield(L, -2, "request");
	return 1;
}
