
################################################################################

cmake_minimum_required(VERSION 3.15)

################################################################################

project(ZAppFrame)

# Built by itself, or as a submodule of an app that does add_subdirectory(external/ZAppFrame)?
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(ZAPPFRAME_TOP_LEVEL ON)
else()
    set(ZAPPFRAME_TOP_LEVEL OFF)
endif()

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_SUPPRESS_REGENERATION true)

####################
# VISUAL C MT MD CONFIGURATION

if("${CMAKE_CXX_COMPILER_ID}" STREQUAL "MSVC")

	set(CMAKE_CONFIGURATION_TYPES "Debug;Release" CACHE STRING "" FORCE)

	# Static CRT in both configs, so the exes run without the VC++ redistributable. /MD is not in
	# CMAKE_CXX_FLAGS_* (CMP0091), so replacing it there does nothing: this variable is what sets it.
	# lunasvg/plutovg inherit it; libjpeg-turbo is told the same thing with WITH_CRT_DLL=OFF.
	# No /openmp: its runtime, vcomp140.dll, exists only as a DLL.
	set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
	if(NOT ZAPPFRAME_TOP_LEVEL)
		# A variable stays in its own directory scope: hand it to the app, which has to match.
		set(CMAKE_MSVC_RUNTIME_LIBRARY "${CMAKE_MSVC_RUNTIME_LIBRARY}" PARENT_SCOPE)
	endif()

else()

	set(CMAKE_CONFIGURATION_TYPES "Debug;Release" CACHE STRING "" FORCE)

endif()


####################
# PROJECTS

####################
# lunasvg (+ its plutovg backend)
#
# A git submodule under external/, an unmodified upstream checkout. It carries the plutovg it
# was tested with.

if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/external/lunasvg/CMakeLists.txt")
    message(FATAL_ERROR
        "external/lunasvg is empty.\n"
        "It is a git submodule. Run:\n"
        "    git submodule update --init --recursive")
endif()

# An SVG is a file from anywhere: it may not make this read other files (a path to a server would
# also hand over the user's sign-in).
set(LUNASVG_DISABLE_EXTERNAL_RESOURCES ON CACHE BOOL "" FORCE)

# Static linkage: lunasvg/plutovg key off BUILD_SHARED_LIBS, not LUNASVG_BUILD_STATIC
# (they define LUNASVG_BUILD_STATIC themselves as a consequence of this being OFF).
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(LUNASVG_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(PLUTOVG_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)

add_subdirectory(external/lunasvg EXCLUDE_FROM_ALL)

# TinyXML-2 parses the panel descriptions. Pin the tested release and link statically.
include(FetchContent)
set(tinyxml2_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(tinyxml2_SHARED_LIBS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(tinyxml2
    GIT_REPOSITORY https://github.com/leethomason/tinyxml2.git
    GIT_TAG 11.0.0
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(tinyxml2)

####################
# libjpeg-turbo (git submodule under external/)
#
# Built as an ExternalProject rather than add_subdirectory: its CMakeLists uses CMAKE_SOURCE_DIR /
# CMAKE_BINARY_DIR throughout and only works as a top-level project. Only the plain libjpeg API
# (jpeg-static) is built: the TurboJPEG wrapper drags in spng plus its own zlib, which would
# collide with the zlib sources compiled into the apps.
#
# SIMD needs NASM at build time; without it libjpeg-turbo still builds, but decodes 2-4x slower.
# winget installs NASM per-user, which is not on PATH for an already-open VS, hence the hint.

if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/external/libjpeg-turbo/CMakeLists.txt")
    message(FATAL_ERROR
        "external/libjpeg-turbo is empty. It is a git submodule. Run:\n"
        "    git submodule update --init --recursive")
endif()

find_program(NASM_EXECUTABLE nasm HINTS "$ENV{LOCALAPPDATA}/bin/NASM" "$ENV{ProgramFiles}/NASM")
if(NASM_EXECUTABLE)
    set(JPEGTURBO_NASM_ARG -DCMAKE_ASM_NASM_COMPILER=${NASM_EXECUTABLE})
else()
    message(WARNING "NASM not found -- libjpeg-turbo will build without SIMD (winget install NASM.NASM)")
endif()

include(ExternalProject)
set(JPEGTURBO_SRC ${CMAKE_CURRENT_LIST_DIR}/external/libjpeg-turbo)
set(JPEGTURBO_BIN ${CMAKE_CURRENT_BINARY_DIR}/libjpeg-turbo)
ExternalProject_Add(libjpeg-turbo-build
    SOURCE_DIR      ${JPEGTURBO_SRC}
    BINARY_DIR      ${JPEGTURBO_BIN}
    CMAKE_ARGS      -DENABLE_SHARED=OFF -DENABLE_STATIC=ON -DWITH_TURBOJPEG=OFF -DWITH_TOOLS=OFF
                    -DWITH_TESTS=OFF -DWITH_CRT_DLL=OFF ${JPEGTURBO_NASM_ARG}
    BUILD_COMMAND   ${CMAKE_COMMAND} --build <BINARY_DIR> --config $<CONFIG> --target jpeg-static
    INSTALL_COMMAND ""
    BUILD_BYPRODUCTS ${JPEGTURBO_BIN}/Release/jpeg-static.lib ${JPEGTURBO_BIN}/Debug/jpeg-static.lib
                     ${JPEGTURBO_BIN}/libjpeg.a
)

# jconfig.h is generated into JPEGTURBO_BIN, which has to exist at generate time for an imported
# target's include dirs even though it is only filled in at build time.
file(MAKE_DIRECTORY ${JPEGTURBO_BIN})
add_library(jpeg-turbo STATIC IMPORTED GLOBAL)
if(MSVC)
    set_target_properties(jpeg-turbo PROPERTIES
        IMPORTED_LOCATION_RELEASE       ${JPEGTURBO_BIN}/Release/jpeg-static.lib
        IMPORTED_LOCATION_DEBUG         ${JPEGTURBO_BIN}/Debug/jpeg-static.lib
        IMPORTED_CONFIGURATIONS         "Release;Debug")
else()
    # Single-config generator; libjpeg-turbo names its static lib plain libjpeg.a off MSVC.
    set_target_properties(jpeg-turbo PROPERTIES IMPORTED_LOCATION ${JPEGTURBO_BIN}/libjpeg.a)
endif()
set_target_properties(jpeg-turbo PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES   "${JPEGTURBO_SRC}/src;${JPEGTURBO_BIN}")
add_dependencies(jpeg-turbo libjpeg-turbo-build)

####################
# SDL3: the portable platform layer (window, input, present), platforms/sdl/Main_SDL.cpp.
# Default on all platforms. Windows can still select the legacy layer for comparison with
#     cmake -S . -B build-win32 -DZFRAMEWORK_SDL=OFF
# Static, like everything else, so the exe still imports only what the OS provides.

if(WIN32)
    option(ZFRAMEWORK_SDL "Use the SDL3 platform layer instead of Win32" ON)
    option(ZFRAMEWORK_FONT_STB "Rasterize glyphs with stb_truetype instead of GDI, to compare them" OFF)
else()
    option(ZFRAMEWORK_SDL "Use the SDL3 platform layer" ON)
endif()

if(ZFRAMEWORK_SDL)
    include(FetchContent)
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
    # Only the video and events subsystems are used: a window and a surface to blit to.
    foreach(sub AUDIO GPU RENDER CAMERA JOYSTICK HAPTIC HIDAPI SENSOR POWER)
        set(SDL_${sub} OFF CACHE BOOL "" FORCE)
    endforeach()
    if(NOT WIN32)
        set(SDL_RENDER ON CACHE BOOL "" FORCE)      # macOS and Wayland have no other way to put a window surface on screen
    endif()
    set(SDL_X11_XSCRNSAVER OFF CACHE BOOL "" FORCE)    # screensaver inhibit; not needed, and its dev package often missing
    FetchContent_Declare(SDL3
        GIT_REPOSITORY  https://github.com/libsdl-org/SDL.git
        GIT_TAG         release-3.4.22
        GIT_SHALLOW     TRUE)
    FetchContent_MakeAvailable(SDL3)
endif()

add_subdirectory(ZFramework)
################################################################################

# Only when this repo is built by itself; an app that has it as a submodule gets just the library.
if(ZAPPFRAME_TOP_LEVEL)
    add_subdirectory(examples)
endif()
