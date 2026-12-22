cmake_minimum_required(VERSION 3.16)
project(PoBMobileHost C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(HOST_SOURCES
    src/main.cpp
    src/render.cpp
    src/font.cpp
    src/image.cpp
    src/api.cpp
    src/subscript.cpp
    src/http.cpp
    src/socket.cpp
    src/fetch.cpp
    third_party/luautf8/lutf8lib.c
)

if (ANDROID)
    # SDL2, LuaJIT and libwebp sources are provided by the Gradle build (see android/app/build.gradle)
    add_subdirectory(${SDL2_SOURCE_DIR} SDL2 EXCLUDE_FROM_ALL)
    set(WEBP_BUILD_ANIM_UTILS OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_CWEBP OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_DWEBP OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_GIF2WEBP OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_IMG2WEBP OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_VWEBP OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_WEBPINFO OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_WEBPMUX OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_EXTRAS OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_LIBWEBPMUX OFF CACHE BOOL "" FORCE)
    add_subdirectory(${WEBP_SOURCE_DIR} webp EXCLUDE_FROM_ALL)

    add_library(luajit STATIC IMPORTED)
    set_target_properties(luajit PROPERTIES IMPORTED_LOCATION ${LUAJIT_DIR}/${ANDROID_ABI}/libluajit.a)

    add_library(main SHARED ${HOST_SOURCES})
    target_include_directories(main PRIVATE src third_party/stb third_party/luautf8 ${LUAJIT_DIR}/include ${WEBP_SOURCE_DIR}/src)
    target_link_libraries(main PRIVATE SDL2 SDL2main webpdecoder luajit GLESv3 EGL z log android m dl)
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SDL2 REQUIRED sdl2)
    # Path of Building needs LuaJIT 2.1 from 2026 or later (it uses ..= and ?. syntax)
    set(LUAJIT_SRC "" CACHE PATH "LuaJIT source tree built with make")
    set(LUAJIT_INCLUDE_DIRS ${LUAJIT_SRC}/src)
    set(LUAJIT_LIBRARIES ${LUAJIT_SRC}/src/libluajit.a dl m)
    pkg_check_modules(WEBP REQUIRED libwebp)
    pkg_check_modules(CURL REQUIRED libcurl)
    find_package(ZLIB REQUIRED)
    add_executable(pob-host ${HOST_SOURCES})
    target_include_directories(pob-host PRIVATE src third_party/stb third_party/luautf8 ${SDL2_INCLUDE_DIRS} ${LUAJIT_INCLUDE_DIRS} ${WEBP_INCLUDE_DIRS})
    target_link_libraries(pob-host PRIVATE ${SDL2_LIBRARIES} ${LUAJIT_LIBRARIES} ${WEBP_LIBRARIES} ${CURL_LIBRARIES} ZLIB::ZLIB GLESv2 pthread)
endif()
