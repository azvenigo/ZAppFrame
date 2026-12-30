# ZAppFrame
A cross platform app (or game) framework that implements (almost) everything from the pixel up. 
The framework uses threading (almost to an extreme) where every gui element (aka ZWin) has its own message queue and thread. Vast majority of the time the threads are asleep waiting on a condition variable, so the application uses very little CPU. I take advantage of OS thread scheduling efficiencies wherever possible.

The system determines visibility lists and in combination with dirty rect system, renders only portions of the screen that have changed.

Windows, Linux and macOS are all built from the same source.

![The Showcase example](examples/images/showcase.png)

This is [examples/Showcase](examples/Showcase). Every square is its own window with its own thread, and everything in it is drawn by the CPU.

# Framework Design and Philosophy
At a high level the idea is not to do computation that doesn't need to be done. If a window hasn't changed, don't spend time repainting it.
So rather than spend time doing micro optimization on getting some image processing sped up, determine if the processing needs to be done at all.

ZBuffer is a 2D surface class that can be clipped, Blt, rasterized, alpha blended. It provides an interface to raw uint32_t pixels in ARGB format. Because it is a software buffer, no stride restrictions are needed and buffers have a contiguous block of pixel data.

All UI is a hierarchy of ZWin elements (windows, or widgets in some systems). Each ZWin spawns its own thread and has its own message queue. Each window renders to its own ZBuffer when it is "invalid", i.e. needs painting. Each window has its own Process function to perform any periodic logic. So paint and process are all called by that ZWin's thread.

The main thread loop handles the interface to the OS, taking input and delivering it to the appropriate internal queues.

High level singletons (via global function pointers with explicit initialization and shutdown to avoid any timing dependencies with lazy instantiation) include:

* ZGraphicSystem
* ZRasterizer
* ZFontSystem
* ZRegistry
* ZMessageSystem
* ZInput
* ZAnimator
* ZTickManager
* ZWinDebugConsole

The framework covers:

* Graphics 
  * 2D Windowing system
  * Color conversion and blending
  * font system
  * Rasterization
  * Transformations
  * Animation system
  * Styling
  * Thumbnail generation and cache
* Messaging
* Persistence
* Threading
* Compression
* Debugging, Logging, Timing

## What it can draw

* Text in any installed font at any size, with gradients, shadows, embossing and wrapping
* SVG, JPEG, PNG and other image files
* Gradients, lines, circles, rounded rectangles, blur, alpha blending
* Shaded and textured polygons. Any ZBuffer can be a texture
* Lit spheres
* Anything else that can be worked out as pixels. A ZBuffer is a plain array of them
* Rich text pages from a small subset of markdown, with pictures, tables and links
* Controls: list boxes, drop-downs, buttons, sliders, switches, check boxes, text entry, pop-up panels and dialogs

Two of the Showcase windows at actual size:

![Fonts window](examples/images/fonts.png)

![Controls window](examples/images/controls.png)

## Platforms

SDL3 provides the window, the input and the final copy to the screen on every platform. Everything above that (windows, messages, drawing, controls) is the same code everywhere. An app has no platform code of its own unless it wants some. The two examples have none.

The one visible difference is fonts. Windows draws them with GDI, and Linux and macOS with stb_truetype, using whatever fonts are installed. Here is the same Showcase on Linux:

![Showcase on Linux](examples/images/showcase-linux.png)

## Performance

Measured on a 16 core Ryzen 9 7950X, Windows 11, at 3840x2160. The GPU isn't used for drawing.

* HelloWorld with nothing moving: no measurable CPU time over 10 seconds
* Showcase, full screen with five windows animating at 60 fps: about 1.7 of the 16 cores
* Putting the windows together for a full 4K frame: 2.0 ms. Copying that to the screen: 3.3 ms
* Copying a 32x32 change to the screen: 0.009 ms, which is why only the parts that changed are sent
* HelloWorld.exe is 4.7 MB, with nothing to install beside it

The numbers in the corners of the Showcase windows are how long each takes to draw itself. To get the others on your machine, set the environment variable `ZBENCH` to a file name and run either example. It writes the results there and quits. Set `ZPERF` instead and the app runs normally, adding the averages to the file every 5 seconds.

## Building

Clone with submodules (ZLibraries, lunasvg and libjpeg-turbo live in external/):

    git clone --recurse-submodules https://github.com/azvenigo/ZAppFrame.git

If you already cloned without them:

    git submodule update --init --recursive

To build against another [ZLibraries](https://github.com/azvenigo/ZLibraries) checkout, set `ZLIBRARIES_DIR` to its path.

Configure and build (on Windows, MSVC with C++20, CMake 3.15 or later):

    cmake -S . -B build
    cmake --build build --config Release

or open the solution CMake writes into `build/`. On Linux (tested with GCC 13 and Clang 18) and macOS, choose the build type in the first step instead:

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build --parallel

On Linux, SDL3 needs the X11 or Wayland development packages. Nothing needs to be built by hand — lunasvg
and libjpeg-turbo are built as part of the normal build, from the pinned submodules.
CMake fetches pinned TinyXML-2 and SDL3 sources on their first configurations. libjpeg-turbo uses NASM for its SIMD code when it is installed
(`winget install NASM.NASM`) and builds without it otherwise, just slower.

The result is the static library `ZFramework`. SDL3 is the default window, input and presentation layer, including on Windows. Configure with `-DZFRAMEWORK_SDL=ON` to switch an existing Windows build directory to SDL3, or `-DZFRAMEWORK_SDL=OFF` to compare against the legacy Win32 layer.

It also builds the two examples, into `build/examples`. [inPOST](https://github.com/azvenigo/inPOST), a photo management tool, is a full app built on it.

## Starting a new app

[examples/HelloWorld](examples/HelloWorld) is meant to be copied. It has a window that draws itself and takes clicks, a panel of controls, and saved settings.

![HelloWorld](examples/images/hello-world.png)

Copy the folder somewhere, then from inside it:

    git init
    git submodule add https://github.com/azvenigo/ZAppFrame.git external/ZAppFrame
    git submodule update --init --recursive
    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build --config Release

`HelloWorld.cpp` is the app and the file to change. `App.cpp` is the startup and shutdown every app needs and can mostly be left alone. Files in `res/` are compiled into the exe.

A window is a class with a Paint:

```cpp
class HelloWin : public ZWin
{
    bool Paint() override
    {
        if (!PrePaintCheck())
            return false;

        const lock_guard<recursive_mutex> lock(mpSurface->GetMutex());
        mpSurface->Fill(0xff203040);
        gStyleCaption.Font()->DrawTextParagraph(mpSurface.get(), "Hello World", mAreaLocal, &gStyleCaption);
        return ZWin::Paint();
    }
};
```

## Adding it to an existing app

Add this repo as a submodule:

    git submodule add https://github.com/azvenigo/ZAppFrame.git external/ZAppFrame
    git submodule update --init --recursive

and in the app's CMakeLists:

    add_subdirectory(external/ZAppFrame)
    add_executable(MyApp WIN32 Main.cpp)
    target_link_libraries(MyApp PRIVATE ZFramework)
    zframework_embed_resources(MyApp ${CMAKE_CURRENT_LIST_DIR}/res)    # optional: compiles res/ into the exe

The library brings the entry point, its include paths and what it links. The app defines the framework's globals (`gpMainWin`, `gGraphicSystem`, `gRegistry`...) and `AppName`, `InitRegistry`, `Initialize` and `Shutdown` in `namespace ZFrameworkApp`.

## Third-party code

- [zlib](https://zlib.net) (from ZLibraries, `external/zlib`), zlib license
- [TinyXML-2](https://github.com/leethomason/tinyxml2) (CMake FetchContent, 11.0.0), zlib license
- [mio](https://github.com/vimpunk/mio) (`external/mio`), MIT
- [lunasvg](https://github.com/sammycage/lunasvg) (submodule) and the [plutovg](https://github.com/sammycage/plutovg) inside it, MIT
- [libjpeg-turbo](https://github.com/libjpeg-turbo/libjpeg-turbo) (submodule), IJG and modified BSD licenses. This software is based in part on the work of the Independent JPEG Group.
- From ZLibraries: [stb_image and stb_image_write](https://github.com/nothings/stb) (public domain / MIT), [easyexif](https://github.com/mayanklahiri/easyexif) (BSD), [JSON for Modern C++](https://github.com/nlohmann/json) (MIT)
