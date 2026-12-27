################################################################################
# What an app's CMakeLists uses besides target_link_libraries(MyApp PRIVATE ZFramework).
################################################################################

get_filename_component(ZAPPFRAME_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(ZAPPFRAME_DIR "${ZAPPFRAME_ROOT}" CACHE INTERNAL "The ZAppFrame checkout in use")

# Compiles every file in RES_DIR (not its subfolders) into TARGET, with any further files named after
# it (a license, say) and the framework's own default_resources, as gEmbeddedFiles / gnEmbeddedFiles
# (see ZEmbedded.h). The framework defaults go last and win a name clash.
#
# CONFIGURE_DEPENDS: a build re-checks the folders, so a new asset is picked up without a manual
# CMake re-run. An asset that is referenced but not embedded makes its button stop painting.
function(zframework_embed_resources TARGET RES_DIR)
    file(GLOB APP_FILES       LIST_DIRECTORIES false CONFIGURE_DEPENDS "${RES_DIR}/*")
    file(GLOB FRAMEWORK_FILES LIST_DIRECTORIES false CONFIGURE_DEPENDS "${ZAPPFRAME_DIR}/ZFramework/default_resources/*")
    set(FILES ${APP_FILES} ${ARGN} ${FRAMEWORK_FILES})

    set(SCRIPT   ${ZAPPFRAME_DIR}/ZFramework/EmbedResources.cmake)
    set(LIST_TXT ${CMAKE_CURRENT_BINARY_DIR}/embedded_res.txt)
    set(OUT_CPP  ${CMAKE_CURRENT_BINARY_DIR}/embedded_res.cpp)

    string(REPLACE ";" "\n" LIST_TEXT "${FILES}")
    file(GENERATE OUTPUT ${LIST_TXT} CONTENT "${LIST_TEXT}\n")

    add_custom_command(
        OUTPUT  ${OUT_CPP}
        COMMAND ${CMAKE_COMMAND} -DLIST=${LIST_TXT} -DOUT=${OUT_CPP} -P ${SCRIPT}
        DEPENDS ${FILES} ${LIST_TXT} ${SCRIPT}
        COMMENT "Embedding resources"
        VERBATIM)
    target_sources(${TARGET} PRIVATE ${OUT_CPP})
endfunction()
