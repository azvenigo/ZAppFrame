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
# ZLibraries: a submodule under external/. -DZLIBRARIES_DIR=<path> to use another checkout.

get_filename_component(ZLIBRARIES_DEFAULT_DIR "${CMAKE_CURRENT_LIST_DIR}/../external/ZLibraries" ABSOLUTE)
set(ZLIBRARIES_DIR "${ZLIBRARIES_DEFAULT_DIR}" CACHE PATH "The ZLibraries checkout")

if(NOT EXISTS "${ZLIBRARIES_DIR}/zhelpers/Registry.h")
    message(FATAL_ERROR
        "ZLibraries not found at ${ZLIBRARIES_DIR}.\n"
        "It is a git submodule. Run:\n"
        "    git submodule update --init --recursive")
endif()

set(COMMON_FILES
${ZLIBRARIES_DIR}/zhelpers/FileHelpers.h      ${ZLIBRARIES_DIR}/zhelpers/FileHelpers.cpp
${ZLIBRARIES_DIR}/zhelpers/HTTPCache.h        ${ZLIBRARIES_DIR}/zhelpers/HTTPCache.cpp
${ZLIBRARIES_DIR}/zhelpers/CLI_Parser.h       ${ZLIBRARIES_DIR}/zhelpers/CLI_Parser.cpp
${ZLIBRARIES_DIR}/zhelpers/CLI_Common.h       ${ZLIBRARIES_DIR}/zhelpers/CLI_Common.cpp
${ZLIBRARIES_DIR}/zhelpers/Table.h            ${ZLIBRARIES_DIR}/zhelpers/Table.cpp
${ZLIBRARIES_DIR}/zhelpers/FormatHelpers.h    ${ZLIBRARIES_DIR}/zhelpers/FormatHelpers.cpp
${ZLIBRARIES_DIR}/zhelpers/DebugHelpers.h     ${ZLIBRARIES_DIR}/zhelpers/DebugHelpers.cpp
${ZLIBRARIES_DIR}/zhelpers/LoggingHelpers.h   ${ZLIBRARIES_DIR}/zhelpers/LoggingHelpers.cpp
${ZLIBRARIES_DIR}/zhelpers/StringHelpers.h    ${ZLIBRARIES_DIR}/zhelpers/StringHelpers.cpp
${ZLIBRARIES_DIR}/zhelpers/RandHelpers.h      ${ZLIBRARIES_DIR}/zhelpers/RandHelpers.cpp
${ZLIBRARIES_DIR}/zhelpers/ThreadPool.h
${ZLIBRARIES_DIR}/zhelpers/Registry.h         ${ZLIBRARIES_DIR}/zhelpers/Registry.cpp
${ZLIBRARIES_DIR}/zhelpers/FileLogger.h       ${ZLIBRARIES_DIR}/zhelpers/FileLogger.cpp
${ZLIBRARIES_DIR}/zhelpers/ZPath.h            ${ZLIBRARIES_DIR}/zhelpers/ZPath.cpp
${ZLIBRARIES_DIR}/zhelpers/ZUpdate.h          ${ZLIBRARIES_DIR}/zhelpers/ZUpdate.cpp
${ZLIBRARIES_DIR}/zhelpers/ZError.h
${ZLIBRARIES_DIR}/zhelpers/ZTrueType.h      ${ZLIBRARIES_DIR}/zhelpers/ZTrueType.cpp
${ZLIBRARIES_DIR}/zhelpers/OSHelpers.h      ${ZLIBRARIES_DIR}/zhelpers/OSHelpers.cpp
${ZLIBRARIES_DIR}/zhelpers/ZFileIndexer.h   ${ZLIBRARIES_DIR}/zhelpers/ZFileIndexer.cpp
${ZLIBRARIES_DIR}/ZZip/zlibAPI.h        ${ZLIBRARIES_DIR}/ZZip/zlibAPI.cpp
${ZLIBRARIES_DIR}/zhelpers/file/ZFile.h       ${ZLIBRARIES_DIR}/zhelpers/file/ZFile.cpp
${ZLIBRARIES_DIR}/zhelpers/file/ZFileLocal.h  ${ZLIBRARIES_DIR}/zhelpers/file/ZFileLocal.cpp
${ZLIBRARIES_DIR}/zhelpers/file/ZFileHTTP.h   ${ZLIBRARIES_DIR}/zhelpers/file/ZFileHTTP.cpp
${ZLIBRARIES_DIR}/zhelpers/file/ZFileRAM.h    ${ZLIBRARIES_DIR}/zhelpers/file/ZFileRAM.cpp
${ZLIBRARIES_DIR}/external/json/json.hpp
${ZLIBRARIES_DIR}/external/stb/stb_image.h
${ZLIBRARIES_DIR}/external/stb/stb_image_write.h
${ZLIBRARIES_DIR}/external/stb/stb_truetype.h
${ZLIBRARIES_DIR}/external/easyexif/exif.h             ${ZLIBRARIES_DIR}/external/easyexif/exif.cpp

${ZLIBRARIES_DIR}/external/zlib/deflate.c   ${ZLIBRARIES_DIR}/external/zlib/inflate.c
${ZLIBRARIES_DIR}/external/zlib/adler32.c   ${ZLIBRARIES_DIR}/external/zlib/zutil.c     ${ZLIBRARIES_DIR}/external/zlib/crc32.c
${ZLIBRARIES_DIR}/external/zlib/trees.c     ${ZLIBRARIES_DIR}/external/zlib/inftrees.c  ${ZLIBRARIES_DIR}/external/zlib/inffast.c
${ZLIBRARIES_DIR}/external/zlib/compress.c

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
ZWinMenu.h            ZWinMenu.cpp
ZSidecar.h            ZSidecar.cpp
ZMainWin.h            ZMainWin.cpp
ZWinPanel.h           ZWinPanel.cpp
ZWinSlider.h          ZWinSlider.cpp
ZWinGauge.h           ZWinGauge.cpp
ZWinControlPanel.h    ZWinControlPanel.cpp
ZWinText.h            ZWinText.cpp
ZWinList.h            ZWinList.cpp
ZWinFileDialog.h      platforms/windows/ZWinFileDialog_Windows.cpp
ZWinPaletteDialog.h   ZWinPaletteDialog.cpp

ZBuffer.h             ZBuffer.cpp
ZColorProfile.h       ZColorProfile.cpp
ZJPEGError.h
ZPNG.h                ZPNG.cpp
ZBMP.h                ZBMP.cpp
ZPDF.h                platforms/windows/ZPDF_Windows.cpp
ZByteReader.h
ZTIFF.h
ZRAW.h                ZRAW.cpp
ZDNG.h                ZDNG.cpp
ZPSD.h                ZPSD.cpp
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
ZKeyBindings.h        ZKeyBindings.cpp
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
ZOneInstance.h        ZOneInstance.cpp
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
    list(APPEND COMMON_FILES ${ZLIBRARIES_DIR}/zhelpers/sha.h ${ZLIBRARIES_DIR}/zhelpers/sha.cpp)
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
    ${ZLIBRARIES_DIR}                 # zhelpers/, and ZZip/zlibAPI.h
    ${ZLIBRARIES_DIR}/external
    ${ZLIBRARIES_DIR}/zhelpers        # zhelpers sources include each other unqualified
    ${ZLIBRARIES_DIR}/zhelpers/file   # ditto for the ZFile* family
    ${ZLIBRARIES_DIR}/external/zlib
    ${ZLIBRARIES_DIR}/external/json
    ${ZLIBRARIES_DIR}/external/stb
    ${CMAKE_CURRENT_LIST_DIR}/platforms/windows
    ${CMAKE_CURRENT_LIST_DIR}/../external
)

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
    target_link_libraries(ZFramework PUBLIC "-framework ImageIO" "-framework CoreFoundation" "-framework Security")    # TIFFs off the clipboard; ZUpdate checks signatures
endif()

# No libcurl: ENABLE_HTTP stays undefined, so zhelpers' ZFileHTTP compiles to nothing and an app
# stays a single exe. The update check (ZUpdate) goes through WinHTTP on Windows and a libcurl
# loaded at run time on Linux and macOS.
