-- Minimal Lua-cURL ("lcurl.safe") compatible shim for the mobile host.
-- Covers the subset of the easy interface that Path of Building uses, on top of
-- the host's native HTTP function (HttpURLConnection on Android).
local http = require("pobhttp")

local M = {
	OPT_URL = "url",
	OPT_HTTPHEADER = "httpheader",
	OPT_USERAGENT = "useragent",
	OPT_ACCEPT_ENCODING = "accept_encoding",
	OPT_FOLLOWLOCATION = "followlocation",
	OPT_POST = "post",
	OPT_POSTFIELDS = "postfields",
	OPT_IPRESOLVE = "ipresolve",
	OPT_PROXY = "proxy",
	OPT_SSL_VERIFYPEER = "ssl_verifypeer",
	OPT_SSL_VERIFYHOST = "ssl_verifyhost",
	OPT_CUSTOMREQUEST = "customrequest",
	OPT_TIMEOUT = "timeout",
	OPT_COOKIE = "cookie",
	INFO_RESPONSE_CODE = "response_code",
	INFO_REDIRECT_URL = "redirect_url",
	INFO_SIZE_DOWNLOAD = "size_download",
	INFO_EFFECTIVE_URL = "effective_url",
	IPRESOLVE_WHATEVER = 0,
	IPRESOLVE_V4 = 1,
	IPRESOLVE_V6 = 2,
}

local Error = {}
Error.__index = Error
function Error:msg() return self.message end
function Error:no() return 1 end
function Error:name() return "CURLE_COULDNT_CONNECT" end
Error.__tostring = function(self) return self.message end

local Easy = {}

function Easy:setopt_url(url) self.opts.url = url return self end
function Easy:setopt_writefunction(f, ctx)
	self.writeFunc = f
	self.writeCtx = ctx
	return self
end
function Easy:setopt_headerfunction(f, ctx)
	self.headerFunc = f
	self.headerCtx = ctx
	return self
end

function Easy:setopt(opt, value, ...)
	if type(opt) == "table" then
		for k, v in pairs(opt) do
			self:setopt(k, v)
		end
		return self
	end
	if opt == "httpheader" then
		self.opts.headers = value
	else
		self.opts[opt] = value
	end
	return self
end

function Easy:escape(s)
	return (tostring(s):gsub("[^%w%-%._~]", function(c)
		return string.format("%%%02X", string.byte(c))
	end))
end

function Easy:unescape(s)
	return (tostring(s):gsub("%%(%x%x)", function(h) return string.char(tonumber(h, 16)) end))
end

local function deliver(func, ctx, data)
	if not func or data == nil or #data == 0 then
		return
	end
	if type(func) == "function" then
		if ctx ~= nil then func(ctx, data) else func(data) end
	elseif type(func) == "table" or type(func) == "userdata" then
		-- file handle or object with :write
		func:write(data)
	end
end

function Easy:perform()
	local o = self.opts
	local method = "GET"
	local body
	if o.postfields ~= nil then
		body = o.postfields
		method = "POST"
	elseif o.post then
		body = ""
		method = "POST"
	end
	if o.customrequest then
		method = o.customrequest
	end
	local headers = {}
	if type(o.headers) == "table" then
		for _, h in ipairs(o.headers) do headers[#headers + 1] = h end
	end
	if o.cookie then
		headers[#headers + 1] = "Cookie: " .. o.cookie
	end
	local follow = o.followlocation and o.followlocation ~= 0 and o.followlocation ~= false
	local resp = http.request({
		url = o.url,
		method = method,
		headers = headers,
		body = body,
		follow = follow and true or false,
		useragent = o.useragent,
		timeout = o.timeout,
	})
	self.info = {
		response_code = resp.code,
		redirect_url = resp.redirect,
		size_download = #(resp.body or ""),
		effective_url = o.url,
	}
	if resp.error and resp.code == 0 then
		return nil, setmetatable({ message = resp.error }, Error)
	end
	deliver(self.headerFunc, self.headerCtx, resp.headers)
	deliver(self.writeFunc, self.writeCtx, resp.body)
	return self
end

function Easy:getinfo(what)
	return self.info and self.info[what]
end

function Easy:close() end
Easy.cleanup = Easy.close
function Easy:reset() self.opts = {} return self end

local EasyMeta = {
	__index = function(t, k)
		local m = Easy[k]
		if m then return m end
		local opt = type(k) == "string" and k:match("^setopt_(.+)$")
		if opt then
			return function(self, v) return self:setopt(opt, v) end
		end
		local info = type(k) == "string" and k:match("^getinfo_(.+)$")
		if info then
			return function(self) return self:getinfo(info) end
		end
	end,
}

function M.easy(opts)
	local e = setmetatable({ opts = {} }, EasyMeta)
	if type(opts) == "table" then
		for k, v in pairs(opts) do
			if k == "url" then e.opts.url = v
			elseif k == "writefunction" then e.writeFunc = v
			elseif k == "headerfunction" then e.headerFunc = v
			else e:setopt(k, v) end
		end
	end
	return e
end

return M
