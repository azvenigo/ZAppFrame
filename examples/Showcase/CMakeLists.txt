add_executable(Showcase WIN32 Showcase.cpp ../HelloWorld/App.cpp ../HelloWorld/App.h)
target_include_directories(Showcase PRIVATE ../HelloWorld)
target_link_libraries(Showcase PRIVATE ZFramework)
if(NOT MSVC)
    target_compile_options(Showcase PRIVATE ${ZAPPFRAME_ARCH_FLAGS} -pthread)
endif()

zframework_embed_resources(Showcase ${CMAKE_CURRENT_LIST_DIR}/res ${CMAKE_CURRENT_LIST_DIR}/../HelloWorld/res/appicon.png)
