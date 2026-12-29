# Builds as part of ZAppFrame, or on its own: copy this folder, add ZAppFrame to it as a submodule in
# external/ZAppFrame, and change the name here and in HelloWorld.cpp.

cmake_minimum_required(VERSION 3.15)
project(HelloWorld)

set(CMAKE_CXX_STANDARD 20)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

if(NOT TARGET ZFramework)
    add_subdirectory(external/ZAppFrame)
endif()

add_executable(HelloWorld WIN32 HelloWorld.cpp App.cpp App.h)
target_link_libraries(HelloWorld PRIVATE ZFramework)
if(NOT MSVC)
    target_compile_options(HelloWorld PRIVATE ${ZAPPFRAME_ARCH_FLAGS} -pthread)
endif()

# Compiles everything in res/ into the exe
zframework_embed_resources(HelloWorld ${CMAKE_CURRENT_LIST_DIR}/res)
