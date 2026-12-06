cmake_minimum_required(VERSION 3.16)

project(tvhp)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(SDL2 REQUIRED)
find_package(RmlUi REQUIRED)
find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)

pkg_check_modules(FREETYPE2 REQUIRED IMPORTED_TARGET freetype2)
pkg_check_modules(MPV REQUIRED IMPORTED_TARGET mpv)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil)
pkg_check_modules(SDL2_IMAGE REQUIRED IMPORTED_TARGET SDL2_image)
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)
pkg_check_modules(OPENSSL REQUIRED IMPORTED_TARGET openssl)

add_executable(tvhp
    src/main.cpp
    src/app.cpp
    src/app_connect.cpp
    src/app_guide.cpp
    src/app_recordings.cpp
    src/app_watch.cpp
    src/config.cpp
    src/format.cpp
    src/gamepad.cpp
    src/htsp.cpp
    src/iconcache.cpp
    src/net/http_client.cpp
    src/player.cpp
    src/tsmux.cpp
    src/RmlUi/RmlUi_Backend_SDL_GL3.cpp
    src/RmlUi/RmlUi_Renderer_GL3.cpp
    src/RmlUi/RmlUi_Platform_SDL.cpp
)

target_compile_options(tvhp PRIVATE -Wall -Werror)
# 2 samples (the default) leave rounded corners stepped; the renderer
# clamps this to what the driver supports.
target_compile_definitions(tvhp PRIVATE RMLUI_NUM_MSAA_SAMPLES=4)
target_include_directories(tvhp PRIVATE src)

add_library(hts STATIC
  libhts/htsmsg.c
  libhts/htsmsg_binary.c
  libhts/htsbuf.c
  libhts/sha1.c
  libhts/net_posix.c
)
target_include_directories(hts PUBLIC libhts)


target_link_libraries(tvhp PRIVATE
    SDL2::SDL2
    SDL2::SDL2main
    RmlUi::Core
    PkgConfig::FREETYPE2
    PkgConfig::MPV
    PkgConfig::FFMPEG
    PkgConfig::SDL2_IMAGE
    PkgConfig::CURL
    PkgConfig::OPENSSL
    Threads::Threads
    ${CMAKE_DL_LIBS}
    hts
)

if(ORBIS)
    # The package's version ("XX.YY" in param.sfo) from the git tag: v0.8 is
    # 00.08, v1.12 is 01.12. A tag build on GitHub names its tag; elsewhere
    # the nearest tag before HEAD (run cmake again after tagging), or 00.00
    # where there is none (a shallow clone).
    if("$ENV{GITHUB_REF_TYPE}" STREQUAL "tag")
        set(TVHP_TAG "$ENV{GITHUB_REF_NAME}")
    else()
        execute_process(COMMAND git describe --tags --abbrev=0
                        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                        OUTPUT_VARIABLE TVHP_TAG OUTPUT_STRIP_TRAILING_WHITESPACE
                        ERROR_QUIET)
        # Configured again when a tag comes or HEAD moves, so a build after
        # tagging is named after the tag.
        execute_process(COMMAND git rev-parse --absolute-git-dir
                        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                        OUTPUT_VARIABLE git_dir OUTPUT_STRIP_TRAILING_WHITESPACE
                        ERROR_QUIET)
        if(git_dir)
            foreach(ref HEAD refs/tags packed-refs)
                if(EXISTS ${git_dir}/${ref})
                    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${git_dir}/${ref})
                endif()
            endforeach()
        endif()
    endif()
    # The package is named after it too: tvhp-v0.08.pkg.
    set(major 0)
    set(minor 0)
    if(TVHP_TAG MATCHES "^v?([0-9]+)\\.([0-9]+)")
        math(EXPR major "${CMAKE_MATCH_1}" OUTPUT_FORMAT DECIMAL)
        math(EXPR minor "${CMAKE_MATCH_2}" OUTPUT_FORMAT DECIMAL)
    endif()
    if(minor LESS 10)
        set(minor "0${minor}")
    endif()
    set(TVHP_VERSION_NAME "${major}.${minor}")
    if(major LESS 10)
        set(major "0${major}")
    endif()
    set(TVHP_PKG_VERSION "${major}.${minor}")
    message(STATUS "tvhp: package version ${TVHP_PKG_VERSION}, tvhp-v${TVHP_VERSION_NAME}.pkg (tag '${TVHP_TAG}')")

    pkg_check_modules(EGL REQUIRED egl)
    pkg_check_modules(GL REQUIRED gl)
    pkg_check_modules(VULKAN REQUIRED vulkan)

    # A non-game app ("gdc"): a PS5 gives only media apps the remote's media
    # keys. Non-games have no /temp0, so this asks for download data
    # (MiB), /download0, where SDL2main (pacbrew 0.8.7+) puts the XDG
    # directories: the settings, the logos, Mesa's shader cache. The content
    # ID is the one earlier versions got, so a new package installs over an
    # old one. ca-bundle.crt is for https (SSL_CERT_FILE, src/main.cpp).
    file(COPY ${CMAKE_SYSROOT}/usr/etc/ca-bundle.crt DESTINATION ${CMAKE_CURRENT_SOURCE_DIR})

    set(TVHP_CONTENT_ID IV0000-BREW04328_00-TVHP000000000000)
    orbis_add_pkg(tvhp
        TITLE tvhp
        TITLE_ID BREW04328
        CONTENT_ID ${TVHP_CONTENT_ID}
        VERSION ${TVHP_PKG_VERSION}
        CATEGORY gdc
        DOWNLOAD_DATA_SIZE 128
        # 0x2 | 0x10000 (7 CPU mode) | 0x800000 (PS4 Pro mode)
        ATTRIBUTE 8454146
        ASSETS sce_sys assets fonts ca-bundle.crt
        MODULES libEGL.so.1 libGL.so.1 libgallium-${EGL_VERSION}.so libvulkan.so.1
    )

    # The package as released: tvhp-v0.08.pkg, a symlink to the SDK's, which
    # is named after the content ID: one package on disk. (CI uploads what
    # it points to.)
    set(TVHP_PKG ${CMAKE_CURRENT_BINARY_DIR}/tvhp-v${TVHP_VERSION_NAME}.pkg)
    add_custom_command(OUTPUT ${TVHP_PKG}
        COMMAND ${CMAKE_COMMAND} -E create_symlink ${TVHP_CONTENT_ID}.pkg ${TVHP_PKG}
        DEPENDS tvhp_pkg ${CMAKE_CURRENT_BINARY_DIR}/${TVHP_CONTENT_ID}.pkg
        VERBATIM)
    add_custom_target(tvhp_named_pkg ALL DEPENDS ${TVHP_PKG})
endif()
