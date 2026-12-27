################################################################################
# ZFramework: the framework as a static library.
#
# Everything an app needs to build against it travels with the target: include paths, the
# definitions its headers rely on, and the libraries it links. An app is just
#
#     target_link_libraries(MyApp PRIVATE ZFramework)
#
# Expects the lunasvg and jpeg-turbo targets to exist already (the root CMakeLists makes them).
################################################################################
cmake_minimum_required(VERSION 3.15)

####################
# ZLibraries: checked out beside the project being built: beside ZAppFrame when that is built by
# itself, beside the app's repo when ZAppFrame is a submodule of one. -DZLIBRARIES_DIR=<path> to
# use one somewhere else.

get_filename_component(ZLIBRARIES_DEFAULT_DIR "${CMAKE_SOURCE_DIR}/../ZLibraries" ABSOLUTE)
set(ZLIBRARIES_DIR "${ZLIBRARIES_DEFAULT_DIR}" CACHE PATH "The ZLibraries checkout")
set(ZLIBRARIES_COMMON "${ZLIBRARIES_DIR}/Common")

if(NOT EXISTS "${ZLIBRARIES_COMMON}/zhelpers/Registry.h")
    message(FATAL_ERROR
        "ZLibraries not found at ${ZLIBRARIES_DIR}.\n"
        "Check it out beside this project, or set ZLIBRARIES_DIR:\n"
        "    git clone https://github.com/azvenigo/ZLibraries.git")
endif()

set(COMMON_FILES
${ZLIBRARIES_COMMON}/zhelpers/FileHelpers.h      ${ZLIBRARIES_COMMON}/zhelpers/FileHelpers.cpp
${ZLIBRARIES_COMMON}/zhelpers/HTTPCache.h        ${ZLIBRARIES_COMMON}/zhelpers/HTTPCache.cpp
${ZLIBRARIES_COMMON}/zhelpers/CLI_Parser.h       ${ZLIBRARIES_COMMON}/zhelpers/CLI_Parser.cpp
${ZLIBRARIES_COMMON}/zhelpers/CLI_Common.h       ${ZLIBRARIES_COMMON}/zhelpers/CLI_Common.cpp
${ZLIBRARIES_COMMON}/zhelpers/Table.h            ${ZLIBRARIES_COMMON}/zhelpers/Table.cpp
${ZLIBRARIES_COMMON}/zhelpers/FormatHelpers.h    ${ZLIBRARIES_COMMON}/zhelpers/FormatHelpers.cpp
${ZLIBRARIES_COMMON}/zhelpers/DebugHelpers.h     ${ZLIBRARIES_COMMON}/zhelpers/DebugHelpers.cpp
${ZLIBRARIES_COMMON}/zhelpers/LoggingHelpers.h   ${ZLIBRARIES_COMMON}/zhelpers/LoggingHelpers.cpp
${ZLIBRARIES_COMMON}/zhelpers/StringHelpers.h    ${ZLIBRARIES_COMMON}/zhelpers/StringHelpers.cpp
${ZLIBRARIES_COMMON}/zhelpers/RandHelpers.h      ${ZLIBRARIES_COMMON}/zhelpers/RandHelpers.cpp
${ZLIBRARIES_COMMON}/zhelpers/ThreadPool.h
${ZLIBRARIES_COMMON}/zhelpers/Registry.h         ${ZLIBRARIES_COMMON}/zhelpers/Registry.cpp
${ZLIBRARIES_COMMON}/zhelpers/FileLogger.h       ${ZLIBRARIES_COMMON}/zhelpers/FileLogger.cpp
${ZLIBRARIES_COMMON}/zhelpers/ZPath.h            ${ZLIBRARIES_COMMON}/zhelpers/ZPath.cpp
${ZLIBRARIES_COMMON}/zhelpers/ZUpdate.h          ${ZLIBRARIES_COMMON}/zhelpers/ZUpdate.cpp
${ZLIBRARIES_COMMON}/zhelpers/ZError.h
${ZLIBRARIES_COMMON}/zhelpers/ZTrueType.h      ${ZLIBRARIES_COMMON}/zhelpers/ZTrueType.cpp
${ZLIBRARIES_COMMON}/zhelpers/OSHelpers.h      ${ZLIBRARIES_COMMON}/zhelpers/OSHelpers.cpp
${ZLIBRARIES_COMMON}/zhelpers/ZFileIndexer.h   ${ZLIBRARIES_COMMON}/zhelpers/ZFileIndexer.cpp
${ZLIBRARIES_COMMON}/../ZZip/zlibAPI.h        ${ZLIBRARIES_COMMON}/../ZZip/zlibAPI.cpp
${ZLIBRARIES_COMMON}/zhelpers/file/ZFile.h       ${ZLIBRARIES_COMMON}/zhelpers/file/ZFile.cpp
${ZLIBRARIES_COMMON}/zhelpers/file/ZFileLocal.h  ${ZLIBRARIES_COMMON}/zhelpers/file/ZFileLocal.cpp
${ZLIBRARIES_COMMON}/zhelpers/file/ZFileHTTP.h   ${ZLIBRARIES_COMMON}/zhelpers/file/ZFileHTTP.cpp
${ZLIBRARIES_COMMON}/zhelpers/file/ZFileRAM.h    ${ZLIBRARIES_COMMON}/zhelpers/file/ZFileRAM.cpp
${ZLIBRARIES_COMMON}/json/json.hpp
${ZLIBRARIES_COMMON}/stb/stb_image.h
${ZLIBRARIES_COMMON}/stb/stb_image_write.h
${ZLIBRARIES_COMMON}/stb/stb_truetype.h
${ZLIBRARIES_COMMON}/easyexif/exif.h             ${ZLIBRARIES_COMMON}/easyexif/exif.cpp

${ZLIBRARIES_COMMON}/zlib/deflate.c   ${ZLIBRARIES_COMMON}/zlib/inflate.c
${ZLIBRARIES_COMMON}/zlib/adler32.c   ${ZLIBRARIES_COMMON}/zlib/zutil.c     ${ZLIBRARIES_COMMON}/zlib/crc32.c
${ZLIBRARIES_COMMON}/zlib/trees.c     ${ZLIBRARIES_COMMON}/zlib/inftrees.c  ${ZLIBRARIES_COMMON}/zlib/inffast.c
${ZLIBRARIES_COMMON}/zlib/compress.c

# libspng, vendored inside libjpeg-turbo, for lossless PNG rewrites (ZPNG). Uses the zlib above.
../external/libjpeg-turbo/src/spng/spng.c
)

####################
# For the apps: zframework_embed_resources(), and where this checkout is

include(${CMAKE_CURRENT_LIST_DIR}/ZFrameworkApp.cmake)

####################
# The CPU to build for: SSE4.2 and up on x86, the compiler's own baseline on ARM. For the apps too.

if(NOT MSVC AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$")
    set(ZAPPFRAME_ARCH_FLAGS "-march=x86-64-v2" CACHE INTERNAL "")
else()
    set(ZAPPFRAME_ARCH_FLAGS "" CACHE INTERNAL "")
endif()

####################
# framework source

set(GUI_FILES
ZWin.h                ZWin.cpp
ZWinBtn.h             ZWinBtn.cpp
ZWinDebugConsole.h    ZWinDebugConsole.cpp
ZWinRichDoc.h         ZWinRichDoc.cpp
ZWinImage.h           ZWinImage.cpp
ZWinKeyHints.h        ZWinKeyHints.cpp
ZMainWin.h            ZMainWin.cpp
ZWinPanel.h           ZWinPanel.cpp
ZWinSlider.h          ZWinSlider.cpp
ZWinControlPanel.h    ZWinControlPanel.cpp
ZWinText.h            ZWinText.cpp
ZWinFileDialog.h      platforms/windows/ZWinFileDialog_Windows.cpp
ZWinPaletteDialog.h   ZWinPaletteDialog.cpp

ZBuffer.h             ZBuffer.cpp
ZColorProfile.h       ZColorProfile.cpp
ZJPEGError.h
ZPNG.h                ZPNG.cpp
ZBMP.h                ZBMP.cpp
ZPDF.h                platforms/windows/ZPDF_Windows.cpp
ZByteReader.h
ZRAW.h                ZRAW.cpp
ZHEIF.h               ZHEIF.cpp

ZGraphicSystem.h      ZGraphicSystem.cpp
ZGUIHelpers.h         ZGUIHelpers.cpp
ZGUIStyle.h           ZGUIStyle.cpp
ZDockSkin.h           ZDockSkin.cpp
ZGUIElements.h        ZGUIElements.cpp

ZThumbCache.h         ZThumbCache.cpp
ZGuard.h
ZRasterizer.h         ZRasterizer.cpp
ZScreenBuffer.h       ZScreenBuffer.cpp
ZScreens.h            ZScreens.cpp
ZFramePerf.h          ZFramePerf.cpp
ZFont.h               ZFont.cpp
ZInput.h              ZInput.cpp
)

set(ZFRAMEWORK_FILES
ZAssert.h
ZDebug.h
ZTypes.h
ZVirtualKeys.h
Resources.h           Resources.cpp
ZAnimator.h           ZAnimator.cpp
ZAnimObjects.h        ZAnimObjects.cpp
ZEmbedded.h           ZEmbedded.cpp
ZSVG.h                ZSVG.cpp
ZMemBuffer.h          ZMemBuffer.cpp
ZMessageSystem.h      ZMessageSystem.cpp
Z3DMath.h
ZStringHelpers.h      ZStringHelpers.cpp
ZTickManager.h        ZTickManager.cpp
ZTimer.h              ZTimer.cpp
ZTransformable.h      ZTransformable.cpp
ZZipAPI.h             ZZipAPI.cpp
platforms/windows/GDIImageTags.h
platforms/windows/Main_Win64.cpp
ZFramework.natvis
)

if(ZFRAMEWORK_SDL)
    list(REMOVE_ITEM ZFRAMEWORK_FILES platforms/windows/Main_Win64.cpp)
    list(APPEND ZFRAMEWORK_FILES platforms/sdl/Main_SDL.cpp platforms/sdl/ZX11Monitors.h platforms/sdl/ZX11Monitors.cpp)
endif()

if(NOT WIN32)
    list(REMOVE_ITEM GUI_FILES platforms/windows/ZWinFileDialog_Windows.cpp platforms/windows/ZPDF_Windows.cpp)
    list(APPEND ZFRAMEWORK_FILES platforms/sdl/ZPlatformStubs.cpp platforms/sdl/ZWinFileDialog_SDL.cpp platforms/sdl/ZClipboard_SDL.cpp)
    # ZUpdate checks downloads with it there (BCrypt on Windows), and loads libcurl with dlopen.
    list(APPEND COMMON_FILES ${ZLIBRARIES_COMMON}/zhelpers/sha.h ${ZLIBRARIES_COMMON}/zhelpers/sha.cpp)
endif()

source_group(Common FILES ${COMMON_FILES})
source_group(ZFramework FILES ${ZFRAMEWORK_FILES})
source_group(ZFramework_GUI FILES ${GUI_FILES})

####################
# PROJECT

add_library(ZFramework STATIC ${COMMON_FILES} ${GUI_FILES} ${ZFRAMEWORK_FILES})

# UTF-8 as the process code page, in every exe that links ZFramework (the manifest says why).
if(WIN32)
    target_sources(ZFramework INTERFACE ${CMAKE_CURRENT_LIST_DIR}/platforms/windows/utf8.manifest)
endif()

target_compile_features(ZFramework PUBLIC cxx_std_20)

target_include_directories(ZFramework PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}
    ${ZLIBRARIES_COMMON}
    ${ZLIBRARIES_COMMON}/zhelpers        # zhelpers sources include each other unqualified
    ${ZLIBRARIES_COMMON}/zhelpers/file   # ditto for the ZFile* family
    ${ZLIBRARIES_COMMON}/zlib
    ${ZLIBRARIES_COMMON}/json
    ${ZLIBRARIES_COMMON}/stb
    ${CMAKE_CURRENT_LIST_DIR}/platforms/windows
    ${CMAKE_CURRENT_LIST_DIR}/../external
)

# For "ZZip/zlibAPI.h". Not ZZip itself: it has a ZZipAPI.h of its own.
target_include_directories(ZFramework PRIVATE ${ZLIBRARIES_COMMON}/..)

# json.hpp is in the framework's headers, so the app has to agree with the library on this.
target_compile_definitions(ZFramework PUBLIC JSON_NOEXCEPTION)

# Linked in statically; spng.h would otherwise declare its functions dllimport.
target_compile_definitions(ZFramework PRIVATE SPNG_STATIC)

# ZUpdate sends the usage counters (ZTally) with its version check when built with this.
target_compile_definitions(ZFramework PUBLIC ENABLE_TALLY)

if(MSVC)
    # zhelpers/ZRam.h uses std::numeric_limits<>::max(), which the windows.h max()
    # macro breaks. ZFile.h pulls in windows.h, so suppress the macros for everything
    # that sees the framework's headers.
    target_compile_definitions(ZFramework PUBLIC _CRT_SECURE_NO_WARNINGS NOMINMAX)
    target_compile_options(ZFramework PUBLIC /wd4251 PRIVATE /W3 /MP)
else()
    target_compile_options(ZFramework PRIVATE -Wall -Wextra ${ZAPPFRAME_ARCH_FLAGS} -pthread)
endif()

target_link_libraries(ZFramework PUBLIC lunasvg jpeg-turbo)
target_link_libraries(ZFramework PRIVATE tinyxml2::tinyxml2)
if(WIN32)
    target_link_libraries(ZFramework PUBLIC
        gdiplus.lib kernel32.lib user32.lib gdi32.lib winspool.lib comdlg32.lib advapi32.lib shell32.lib
        ole32.lib oleaut32.lib uuid.lib Version.lib windowscodecs.lib
        windowsapp.lib)     # C++/WinRT, for Windows.Data.Pdf (ZPDF)
endif()

# Glyphs from stb_truetype rather than GDI (always, off Windows).
if(ZFRAMEWORK_FONT_STB OR NOT WIN32)
    target_compile_definitions(ZFramework PUBLIC ZFONT_STB)
endif()

if(ZFRAMEWORK_SDL)
    target_compile_definitions(ZFramework PUBLIC ZPLATFORM_SDL)
    target_link_libraries(ZFramework PUBLIC SDL3::SDL3-static)
endif()

if(NOT WIN32)
    target_link_libraries(ZFramework PUBLIC ${CMAKE_DL_LIBS})    # ZUpdate dlopens libcurl
endif()

if(APPLE)
    target_link_libraries(ZFramework PUBLIC "-framework ImageIO" "-framework CoreFoundation")    # TIFFs off the clipboard
endif()

# No libcurl: ENABLE_HTTP stays undefined, so zhelpers' ZFileHTTP compiles to nothing and an app
# stays a single exe. The update check (ZUpdate) goes through WinHTTP on Windows and a libcurl
# loaded at run time on Linux.
