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
set(MOVIEBLAST_KIT2D_SOURCE_DIR "" CACHE PATH "Optional path to local kit2d checkout")
set(MOVIEBLAST_KITFS_SOURCE_DIR "" CACHE PATH "Optional path to local kitfs checkout")
set(MOVIEBLAST_VLC_DIR "" CACHE PATH "Optional path to VLC root (e.g. /Applications/VLC.app/Contents/MacOS)")

find_package(Threads REQUIRED)

# -----------------------------------------------------------------------------
# SDL3
# -----------------------------------------------------------------------------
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
if(NOT TARGET SDL3::SDL3)
    message(FATAL_ERROR "SDL3 not found. Install SDL3 (e.g. brew install sdl3) or provide SDL3_DIR.")
endif()

# -----------------------------------------------------------------------------
# kit2d (v0.7, external backend bridged over SDL3)
# -----------------------------------------------------------------------------
set(KIT2D_BACKEND "external" CACHE STRING "Use MovieBlast SDL3 external backend for kit2d" FORCE)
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

    if(NOT MOVIEBLAST_HAS_LIBVLC)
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
if(APPLE)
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
# Executable: movieblast
# -----------------------------------------------------------------------------
add_executable(movieblast app/main.cpp)
target_link_libraries(movieblast PRIVATE movieblast_ui SDL3::SDL3)
if(MOVIEBLAST_VLC_RPATH)
    set_target_properties(movieblast PROPERTIES
        BUILD_RPATH "${MOVIEBLAST_VLC_RPATH}"
        INSTALL_RPATH "${MOVIEBLAST_VLC_RPATH}"
    )
endif()
movieblast_enable_warnings(movieblast)

# -----------------------------------------------------------------------------
# Tests
# -----------------------------------------------------------------------------
if(MOVIEBLAST_BUILD_TESTS)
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

    movieblast_add_test(movieblast_vfs_config_tests tests/VfsAndConfigTests.cpp)
    target_link_libraries(movieblast_vfs_config_tests PRIVATE movieblast_media)

    movieblast_add_test(movieblast_app_tests tests/AppIntegrationTests.cpp)
    target_link_libraries(movieblast_app_tests PRIVATE movieblast_ui)
    if(APPLE OR UNIX)
        set_tests_properties(movieblast_app_tests PROPERTIES
            ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy"
        )
    endif()
endif()
