#!/usr/bin/env bash
# Fetch and prepare third-party sources for the Android build.
# usage: fetch_deps.sh <deps dir>     (needs ANDROID_NDK_HOME for the LuaJIT cross build)
set -euo pipefail
DEPS="${1:?deps dir}"
mkdir -p "$DEPS"
cd "$DEPS"

SDL_TAG=release-2.30.9
WEBP_TAG=v1.4.0
# Path of Building's runtime uses this LuaJIT revision (see PoB's Dockerfile); it adds ..= and ?. syntax
LUAJIT_REV=2460b3ff93a1c955de3d62cfc825de7d68dc272e

[ -d SDL ] || git clone --depth 1 --branch "$SDL_TAG" https://github.com/libsdl-org/SDL.git SDL
[ -d libwebp ] || git clone --depth 1 --branch "$WEBP_TAG" https://github.com/webmproject/libwebp.git libwebp
if [ ! -d LuaJIT ]; then
	git clone https://github.com/LuaJIT/LuaJIT.git LuaJIT
	git -C LuaJIT checkout -q "$LUAJIT_REV"
fi

# Cross-compile LuaJIT for arm64 Android (static, position independent)
OUT="$DEPS/luajit-android"
if [ ! -f "$OUT/arm64-v8a/libluajit.a" ]; then
	NDKBIN="$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin"
	NDKCC="$NDKBIN/aarch64-linux-android24-clang"
	make -C LuaJIT clean >/dev/null
	make -C LuaJIT -j"$(nproc)" amalg \
		CROSS="$NDKBIN/llvm-" \
		STATIC_CC="$NDKCC -fPIC" DYNAMIC_CC="$NDKCC -fPIC" \
		TARGET_LD="$NDKCC" TARGET_AR="$NDKBIN/llvm-ar rcus" TARGET_STRIP="$NDKBIN/llvm-strip" \
		BUILDMODE=static
	mkdir -p "$OUT/arm64-v8a" "$OUT/include"
	cp LuaJIT/src/libluajit.a "$OUT/arm64-v8a/"
	cp LuaJIT/src/lua.h LuaJIT/src/lualib.h LuaJIT/src/lauxlib.h LuaJIT/src/luaconf.h LuaJIT/src/lua.hpp LuaJIT/src/luajit.h "$OUT/include/"
fi
echo "deps ready in $DEPS"
