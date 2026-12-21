cmake_minimum_required(VERSION 3.24)
project(movieblast VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

if(APPLE)
    enable_language(OBJCXX)
endif()

option(MOVIEBLAST_BUILD_TESTS "Build MovieBlast unit and integration tests" ON)
option(MOVIEBLAST_ENABLE_LIBVLC "Enable LibVLC playback backend when installed" ON)
option(MOVIEBLAST_FETCH_LIBSMB2 "Fetch libsmb2 via KitFS for full SMB2/SMB3 browsing" ON)
option(MOVIEBLAST_USE_BUNDLED_SDL3 "Build SDL3 from source instead of find_package" OFF)
set(MOVIEBLAST_SDL3_SOURCE_DIR "" CACHE PATH "Optional path to local SDL3 checkout")
set(MOVIEBLAST_KIT2D_SOURCE_DIR "" CACHE PATH "Optional path to local kit2d checkout")
set(MOVIEBLAST_KITFS_SOURCE_DIR "" CACHE PATH "Optional path to local kitfs checkout")
set(MOVIEBLAST_VLC_DIR "" CACHE PATH "Optional path to VLC root (e.g. /Applications/VLC.app/Contents/MacOS)")
set(MOVIEBLAST_ANDROID_LIBVLC_SO "" CACHE FILEPATH "Optional path to Android libvlc.so extracted from libvlc-all AAR")
set(MOVIEBLAST_ANDROID_VLC_INCLUDE_DIR "" CACHE PATH "Optional path to VLC C headers (containing vlc/vlc.h) for Android")

find_package(Threads REQUIRED)

set(_mb_ttf_default ON)
if(APPLE)
    set(_mb_ttf_default OFF) # Keep native CoreText on Apple platforms.
endif()
option(MOVIEBLAST_USE_TTF_SUBTITLES "Use Kit2D SDL3_ttf subtitles" ${_mb_ttf_default})

# -----------------------------------------------------------------------------
# SDL3
# -----------------------------------------------------------------------------
if(ANDROID OR MOVIEBLAST_USE_BUNDLED_SDL3)
    if(NOT TARGET SDL3::SDL3)
        if(MOVIEBLAST_SDL3_SOURCE_DIR AND EXISTS "${MOVIEBLAST_SDL3_SOURCE_DIR}/CMakeLists.txt")
            set(_mb_sdl3_dir "${MOVIEBLAST_SDL3_SOURCE_DIR}")
        elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../fishing-arcade/.deps/SDL3-3.2.12/CMakeLists.txt")
            set(_mb_sdl3_dir "${CMAKE_CURRENT_SOURCE_DIR}/../fishing-arcade/.deps/SDL3-3.2.12")
        elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../drive-or-hyde/.deps/verified/9734f308e130c64a2b4df6bca5884c5aca577ee6c7c77ab3379474ea85e51f96/SDL3-3.2.12/CMakeLists.txt")
            set(_mb_sdl3_dir "${CMAKE_CURRENT_SOURCE_DIR}/../drive-or-hyde/.deps/verified/9734f308e130c64a2b4df6bca5884c5aca577ee6c7c77ab3379474ea85e51f96/SDL3-3.2.12")
        else()
            include(FetchContent)
            FetchContent_Declare(
                SDL3
                URL https://github.com/libsdl-org/SDL/releases/download/release-3.2.12/SDL3-3.2.12.tar.gz
                URL_HASH SHA256=9734f308e130c64a2b4df6bca5884c5aca577ee6c7c77ab3379474ea85e51f96
            )
            set(SDL_SHARED ON CACHE BOOL "" FORCE)
            set(SDL_STATIC OFF CACHE BOOL "" FORCE)
            set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
            set(SDL_TESTS OFF CACHE BOOL "" FORCE)
            set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
            set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
            FetchContent_MakeAvailable(SDL3)
        endif()

        if(DEFINED _mb_sdl3_dir)
            set(_mb_saved_shared "${BUILD_SHARED_LIBS}")
            set(BUILD_SHARED_LIBS ON CACHE BOOL "" FORCE)
            set(SDL_SHARED ON CACHE BOOL "" FORCE)
            set(SDL_STATIC OFF CACHE BOOL "" FORCE)
            set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
            set(SDL_TESTS OFF CACHE BOOL "" FORCE)
            set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
            set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
            add_subdirectory("${_mb_sdl3_dir}" "${CMAKE_CURRENT_BINARY_DIR}/sdl3-build" EXCLUDE_FROM_ALL)
            if(_mb_saved_shared)
                set(BUILD_SHARED_LIBS "${_mb_saved_shared}" CACHE BOOL "" FORCE)
            else()
                set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
            endif()
        endif()
    endif()
else()
    find_package(SDL3 3.2.12 CONFIG QUIET)
    if(NOT TARGET SDL3::SDL3)
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(SDL3_PC QUIET IMPORTED_TARGET sdl3)
            if(SDL3_PC_FOUND)
                add_library(SDL3::SDL3 ALIAS PkgConfig::SDL3_PC)
            endif()
        endif()
    endif()
endif()
if(NOT TARGET SDL3::SDL3)
    message(FATAL_ERROR "SDL3 not found. Install SDL3 (e.g. brew install sdl3) or provide SDL3_DIR.")
endif()

# -----------------------------------------------------------------------------
# kit2d (v0.7, external backend bridged over SDL3)
# -----------------------------------------------------------------------------
if(MOVIEBLAST_USE_TTF_SUBTITLES)
    include(cmake/MovieBlastSdlTtf.cmake)
    set(KIT2D_BUILD_TEXT ON CACHE BOOL "Build fonts for MovieBlast subtitles" FORCE)
endif()
set(KIT2D_BACKEND "external" CACHE STRING "Use MovieBlast SDL3 external backend for kit2d" FORCE)
if(NOT TARGET SDL3_ttf::SDL3_ttf AND NOT ANDROID)
    find_package(SDL3_ttf 3.2 CONFIG QUIET)
endif()
if(TARGET SDL3_ttf::SDL3_ttf)
    set(KIT2D_BUILD_TEXT ON CACHE BOOL "Use smooth KitFS browser fonts" FORCE)
endif()
set(KIT2D_ASYNC_ASSETS OFF CACHE BOOL "Disable kit2d async asset worker threads" FORCE)
set(KIT2D_BUILD_EXAMPLE OFF CACHE BOOL "Disable kit2d example" FORCE)
set(KIT2D_BUILD_ATLAS OFF CACHE BOOL "Disable kit2d atlas CLI" FORCE)
set(KIT2D_BUILD_COLLISION_EDITOR OFF CACHE BOOL "Disable kit2d collision editor" FORCE)

set(_mb_saved_build_testing "${BUILD_TESTING}")
set(BUILD_TESTING OFF CACHE BOOL "Temporarily disable subproject tests" FORCE)

if(MOVIEBLAST_KIT2D_SOURCE_DIR AND EXISTS "${MOVIEBLAST_KIT2D_SOURCE_DIR}/CMakeLists.txt")
    set(_mb_kit2d_dir "${MOVIEBLAST_KIT2D_SOURCE_DIR}")
elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../kit2d/CMakeLists.txt")
    set(_mb_kit2d_dir "${CMAKE_CURRENT_SOURCE_DIR}/../kit2d")
elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../retroblast/third_party/kit2d/CMakeLists.txt")
    set(_mb_kit2d_dir "${CMAKE_CURRENT_SOURCE_DIR}/../retroblast/third_party/kit2d")
else()
    include(FetchContent)
    FetchContent_Declare(
        kit2d
        GIT_REPOSITORY https://github.com/deianvn/kit2d.git
        GIT_TAG v0.7
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(kit2d)
endif()

if(DEFINED _mb_kit2d_dir)
    add_subdirectory("${_mb_kit2d_dir}" "${CMAKE_CURRENT_BINARY_DIR}/kit2d-build" EXCLUDE_FROM_ALL)
endif()

set(BUILD_TESTING "${_mb_saved_build_testing}" CACHE BOOL "Restore BUILD_TESTING" FORCE)

# -----------------------------------------------------------------------------
# KitFS (SMB/SMBS via libsmb2, WebDAV/WebDAVS, FTP/FTPS, Local + kit2d TV UI)
# -----------------------------------------------------------------------------
if(MOVIEBLAST_KITFS_SOURCE_DIR AND EXISTS "${MOVIEBLAST_KITFS_SOURCE_DIR}/CMakeLists.txt")
    set(_mb_kitfs_dir "${MOVIEBLAST_KITFS_SOURCE_DIR}")
elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../kitfs/CMakeLists.txt")
    set(_mb_kitfs_dir "${CMAKE_CURRENT_SOURCE_DIR}/../kitfs")
else()
    message(FATAL_ERROR "KitFS not found in ../kitfs. Set -DMOVIEBLAST_KITFS_SOURCE_DIR=<path>.")
endif()

if(NOT KITFS_LIBSMB2_SOURCE_DIR)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../retroblast/build/_deps/libsmb2-src/CMakeLists.txt")
        set(KITFS_LIBSMB2_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../retroblast/build/_deps/libsmb2-src"
            CACHE PATH "Reused local libsmb2 checkout" FORCE)
    endif()
endif()

set(KITFS_BUILD_UI ON CACHE BOOL "Build KitFS kit2d UI" FORCE)
set(KITFS_BUILD_DEMO OFF CACHE BOOL "Disable KitFS demo" FORCE)
set(KITFS_BUILD_TESTS OFF CACHE BOOL "Disable KitFS tests" FORCE)
set(KITFS_INSTALL OFF CACHE BOOL "Disable KitFS install rules" FORCE)
set(KITFS_ENABLE_LIBSMB2 ON CACHE BOOL "Enable SMB2/SMB3 support" FORCE)
set(KITFS_FETCH_LIBSMB2 ${MOVIEBLAST_FETCH_LIBSMB2} CACHE BOOL "Fetch libsmb2 if missing" FORCE)
add_subdirectory("${_mb_kitfs_dir}" "${CMAKE_CURRENT_BINARY_DIR}/kitfs-build" EXCLUDE_FROM_ALL)

# -----------------------------------------------------------------------------
# LibVLC 3.x discovery (macOS VLC.app bundle or system pkg-config)
# -----------------------------------------------------------------------------
set(MOVIEBLAST_HAS_LIBVLC 0)
set(MOVIEBLAST_VLC_INCLUDE_DIR "")
set(MOVIEBLAST_VLC_LIBRARY "")
set(MOVIEBLAST_VLC_RPATH "")
set(MOVIEBLAST_VLC_PLUGINS_DIR "")

if(MOVIEBLAST_ENABLE_LIBVLC)
    if(ANDROID)
        if(MOVIEBLAST_ANDROID_LIBVLC_SO AND EXISTS "${MOVIEBLAST_ANDROID_LIBVLC_SO}" AND
           MOVIEBLAST_ANDROID_VLC_INCLUDE_DIR AND EXISTS "${MOVIEBLAST_ANDROID_VLC_INCLUDE_DIR}/vlc/vlc.h")
            add_library(movieblast_android_vlc SHARED IMPORTED)
            set_target_properties(movieblast_android_vlc PROPERTIES
                IMPORTED_LOCATION "${MOVIEBLAST_ANDROID_LIBVLC_SO}"
                INTERFACE_INCLUDE_DIRECTORIES "${MOVIEBLAST_ANDROID_VLC_INCLUDE_DIR}"
            )
            set(MOVIEBLAST_HAS_LIBVLC 1)
            set(MOVIEBLAST_VLC_TARGET movieblast_android_vlc)
        endif()
    else()
        set(_vlc_search_roots "")
        if(MOVIEBLAST_VLC_DIR)
            list(APPEND _vlc_search_roots "${MOVIEBLAST_VLC_DIR}")
        endif()
        if(APPLE)
            list(APPEND _vlc_search_roots
                "/Applications/VLC.app/Contents/MacOS"
                "$ENV{HOME}/Applications/VLC.app/Contents/MacOS"
            )
        endif()

        foreach(_root IN LISTS _vlc_search_roots)
            if(EXISTS "${_root}/include/vlc/vlc.h" AND EXISTS "${_root}/lib/libvlc.dylib")
                set(MOVIEBLAST_VLC_INCLUDE_DIR "${_root}/include")
                set(MOVIEBLAST_VLC_LIBRARY "${_root}/lib/libvlc.dylib")
                set(MOVIEBLAST_VLC_RPATH "${_root}/lib")
                if(EXISTS "${_root}/plugins")
                    set(MOVIEBLAST_VLC_PLUGINS_DIR "${_root}/plugins")
                endif()
                set(MOVIEBLAST_HAS_LIBVLC 1)
                break()
            endif()
        endforeach()

        if(NOT MOVIEBLAST_HAS_LIBVLC AND NOT CMAKE_CROSSCOMPILING)
            find_package(PkgConfig QUIET)
            if(PkgConfig_FOUND)
                pkg_check_modules(LIBVLC_PC QUIET IMPORTED_TARGET libvlc)
                if(LIBVLC_PC_FOUND)
                    set(MOVIEBLAST_HAS_LIBVLC 1)
                    set(MOVIEBLAST_VLC_TARGET PkgConfig::LIBVLC_PC)
                endif()
            endif()
        endif()
    endif()
endif()

if(MOVIEBLAST_HAS_LIBVLC)
    message(STATUS "MovieBlast: LibVLC enabled (${MOVIEBLAST_VLC_LIBRARY}${MOVIEBLAST_VLC_TARGET})")
else()
    message(WARNING "MovieBlast: LibVLC not found; building with MockMediaEngine fallback only.")
endif()

function(movieblast_enable_warnings target)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    elseif(MSVC)
        target_compile_options(${target} PRIVATE /W4)
    endif()
endfunction()

# -----------------------------------------------------------------------------
# Module 1: movieblast_core (VFS buffering, 10s segment seek, config, subtitles)
# -----------------------------------------------------------------------------
add_library(movieblast_core STATIC
    src/core/BufferedVfsStream.cpp
    src/core/LaunchHandoff.cpp
    src/core/SegmentSeekController.cpp
    src/core/PlayerConfig.cpp
    src/subtitles/CharsetConverter.cpp
    src/subtitles/SubtitleParser.cpp
)
target_include_directories(movieblast_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(movieblast_core PUBLIC
    KitFS::kitfs
    Threads::Threads
)
movieblast_enable_warnings(movieblast_core)

# -----------------------------------------------------------------------------
# Module 2: movieblast_media (LibVLC streaming engine, Mock engine, 10s thumbs)
# -----------------------------------------------------------------------------
set(MOVIEBLAST_MEDIA_SOURCES
    src/media/MediaEngine.cpp
    src/media/AsyncMediaEngine.cpp
    src/media/MockMediaEngine.cpp
    src/media/ThumbnailService.cpp
)
if(MOVIEBLAST_HAS_LIBVLC)
    list(APPEND MOVIEBLAST_MEDIA_SOURCES src/media/VlcMediaEngine.cpp)
endif()

add_library(movieblast_media STATIC ${MOVIEBLAST_MEDIA_SOURCES})
target_include_directories(movieblast_media PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(movieblast_media PUBLIC
    movieblast_core
    KitFS::kitfs
    Threads::Threads
)
target_compile_definitions(movieblast_media PUBLIC
    MOVIEBLAST_HAS_LIBVLC=${MOVIEBLAST_HAS_LIBVLC}
)
if(MOVIEBLAST_VLC_PLUGINS_DIR)
    target_compile_definitions(movieblast_media PUBLIC
        MOVIEBLAST_DEFAULT_VLC_PLUGINS_DIR="${MOVIEBLAST_VLC_PLUGINS_DIR}"
    )
endif()
if(MOVIEBLAST_HAS_LIBVLC)
    if(MOVIEBLAST_VLC_TARGET)
        target_link_libraries(movieblast_media PUBLIC ${MOVIEBLAST_VLC_TARGET})
    else()
        target_include_directories(movieblast_media PUBLIC "${MOVIEBLAST_VLC_INCLUDE_DIR}")
        target_link_libraries(movieblast_media PUBLIC "${MOVIEBLAST_VLC_LIBRARY}")
    endif()
endif()
movieblast_enable_warnings(movieblast_media)

# -----------------------------------------------------------------------------
# Module 3: movieblast_ui (kit2d external SDL3 bridge, Unicode subtitle renderer, TV App)
# -----------------------------------------------------------------------------
set(MOVIEBLAST_UI_SOURCES
    src/platform/Kit2dSdlBackend.cpp
    src/platform/SdlPlatform.cpp
    src/ui/BitmapFont.cpp
    src/ui/MovieBlastApp.cpp
)
if(MOVIEBLAST_USE_TTF_SUBTITLES)
    list(APPEND MOVIEBLAST_UI_SOURCES src/subtitles/SubtitleRendererTtf.cpp)
elseif(APPLE)
    list(APPEND MOVIEBLAST_UI_SOURCES src/subtitles/SubtitleRendererMac.mm)
    set_source_files_properties(src/subtitles/SubtitleRendererMac.mm PROPERTIES
        COMPILE_FLAGS "-fobjc-arc"
    )
else()
    list(APPEND MOVIEBLAST_UI_SOURCES src/subtitles/SubtitleRendererFallback.cpp)
endif()

add_library(movieblast_ui STATIC ${MOVIEBLAST_UI_SOURCES})
target_include_directories(movieblast_ui PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(movieblast_ui PUBLIC
    movieblast_media
    KitFS::ui
    Kit2D::scene
    SDL3::SDL3
)
if(MOVIEBLAST_USE_TTF_SUBTITLES)
    target_link_libraries(movieblast_ui PUBLIC Kit2D::text)
    if(NOT ANDROID)
        target_compile_definitions(movieblast_ui PRIVATE
            MOVIEBLAST_SUBTITLE_FONT_PATH="${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/NotoSans-Regular.ttf")
    endif()
endif()
if(APPLE)
    find_library(MB_CORETEXT CoreText REQUIRED)
    find_library(MB_COREGRAPHICS CoreGraphics REQUIRED)
    find_library(MB_COREFOUNDATION CoreFoundation REQUIRED)
    target_link_libraries(movieblast_ui PUBLIC
        "${MB_CORETEXT}"
        "${MB_COREGRAPHICS}"
        "${MB_COREFOUNDATION}"
    )
endif()
movieblast_enable_warnings(movieblast_ui)

# -----------------------------------------------------------------------------
# Executable / Android Shared Entry: movieblast (libmain.so on Android)
# -----------------------------------------------------------------------------
if(ANDROID)
    add_library(movieblast SHARED app/main.cpp)
    set_target_properties(movieblast PROPERTIES OUTPUT_NAME main)
    if(TARGET smb2)
        # libvlc.so on Android exports an older internal libsmb2 ABI globally.
        # Pull all of KitFS's static libsmb2 into libmain.so BEFORE libvlc.so and bind/hide
        # static archive symbols so KitFS never calls into libvlc.so's incompatible smb2_* symbols!
        target_link_libraries(movieblast PRIVATE
            $<LINK_LIBRARY:WHOLE_ARCHIVE,smb2>
            movieblast_ui
            SDL3::SDL3
            log
            android
        )
    else()
        target_link_libraries(movieblast PRIVATE movieblast_ui SDL3::SDL3 log android)
    endif()
    target_link_options(movieblast PRIVATE -Wl,-Bsymbolic -Wl,--exclude-libs,ALL)
else()
    add_executable(movieblast app/main.cpp)
    target_link_libraries(movieblast PRIVATE movieblast_ui SDL3::SDL3)
    if(MOVIEBLAST_VLC_RPATH)
        set_target_properties(movieblast PROPERTIES
            BUILD_RPATH "${MOVIEBLAST_VLC_RPATH}"
            INSTALL_RPATH "${MOVIEBLAST_VLC_RPATH}"
        )
    endif()
endif()
movieblast_enable_warnings(movieblast)

# -----------------------------------------------------------------------------
# Tests
# -----------------------------------------------------------------------------
if(MOVIEBLAST_BUILD_TESTS AND NOT ANDROID)
    enable_testing()

    function(movieblast_add_test target source)
        add_executable(${target} ${source})
        target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests")
        movieblast_enable_warnings(${target})
        if(MOVIEBLAST_VLC_RPATH)
            set_target_properties(${target} PROPERTIES BUILD_RPATH "${MOVIEBLAST_VLC_RPATH}")
        endif()
        add_test(NAME ${target} COMMAND ${target})
    endfunction()

    movieblast_add_test(movieblast_seek_tests tests/SeekControllerTests.cpp)
    target_link_libraries(movieblast_seek_tests PRIVATE movieblast_core)

    movieblast_add_test(movieblast_subtitle_tests tests/SubtitleTests.cpp)
    target_link_libraries(movieblast_subtitle_tests PRIVATE movieblast_core)

    if(MOVIEBLAST_USE_TTF_SUBTITLES)
        movieblast_add_test(movieblast_subtitle_render_tests tests/SubtitleRenderingTests.cpp)
        target_link_libraries(movieblast_subtitle_render_tests PRIVATE movieblast_ui)
        target_compile_definitions(movieblast_subtitle_render_tests PRIVATE
            MOVIEBLAST_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/NotoSans-Regular.ttf")
    endif()

    movieblast_add_test(movieblast_vfs_config_tests tests/VfsAndConfigTests.cpp)
    target_link_libraries(movieblast_vfs_config_tests PRIVATE movieblast_media)

    movieblast_add_test(movieblast_async_media_tests tests/AsyncMediaEngineTests.cpp)
    target_link_libraries(movieblast_async_media_tests PRIVATE movieblast_media)
    set_tests_properties(movieblast_async_media_tests PROPERTIES TIMEOUT 25)

    movieblast_add_test(movieblast_app_tests tests/AppIntegrationTests.cpp)
    target_link_libraries(movieblast_app_tests PRIVATE movieblast_ui)
    if(APPLE OR UNIX)
        set_tests_properties(movieblast_app_tests PROPERTIES
            ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy"
        )
    endif()
endif()
