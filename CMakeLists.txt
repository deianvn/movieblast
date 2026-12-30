cmake_minimum_required(VERSION 3.24)
project(movieblast VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

option(MOVIEBLAST_BUILD_TESTS "Build MovieBlast unit and integration tests" ON)
option(MOVIEBLAST_ENABLE_LIBVLC "Enable LibVLC playback backend when installed" ON)
option(MOVIEBLAST_FETCH_LIBSMB2 "Fetch libsmb2 via KitFS for full SMB2/SMB3 browsing" ON)
set(MOVIEBLAST_KIT2D_SOURCE_DIR "" CACHE PATH "Optional path to local kit2d checkout")
set(MOVIEBLAST_KITFS_SOURCE_DIR "" CACHE PATH "Optional path to local kitfs checkout")
set(MOVIEBLAST_VLC_DIR "" CACHE PATH "Optional path to VLC root (e.g. /Applications/VLC.app/Contents/MacOS)")
set(MOVIEBLAST_ANDROID_LIBVLC_SO "" CACHE FILEPATH "Optional path to Android libvlc.so extracted from libvlc-all AAR")
set(MOVIEBLAST_ANDROID_LIBVLC_DIR "" CACHE PATH "Optional path to per-ABI Android libvlc.so directories")
set(MOVIEBLAST_ANDROID_VLC_INCLUDE_DIR "" CACHE PATH "Optional path to VLC C headers (containing vlc/vlc.h) for Android")

find_package(Threads REQUIRED)

set(_mb_ttf_default ON)
if(APPLE)
    set(_mb_ttf_default OFF) # Keep native CoreText on Apple platforms.
endif()
option(MOVIEBLAST_USE_TTF_SUBTITLES "Use Kit2D TrueType subtitles" ${_mb_ttf_default})

# -----------------------------------------------------------------------------
# Kit2D owns the window, native entry point, rendering and input.
if(NOT MOVIEBLAST_KIT2D_SOURCE_DIR)
    set(MOVIEBLAST_KIT2D_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../kit2d")
endif()
if(MOVIEBLAST_USE_TTF_SUBTITLES)
    set(KIT2D_BUILD_TEXT ON)
endif()
include("${MOVIEBLAST_KIT2D_SOURCE_DIR}/cmake-modules/Kit2DApplication.cmake")
kit2d_add_application_runtime()

# -----------------------------------------------------------------------------
# KitFS (SMB/SMBS via libsmb2, WebDAV/WebDAVS, FTP/FTPS, Local + kit2d TV UI)
# -----------------------------------------------------------------------------
if(MOVIEBLAST_KITFS_SOURCE_DIR AND EXISTS "${MOVIEBLAST_KITFS_SOURCE_DIR}/CMakeLists.txt")
    set(_mb_kitfs_dir "${MOVIEBLAST_KITFS_SOURCE_DIR}")
elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../kitfs/CMakeLists.txt")
    set(_mb_kitfs_dir "${CMAKE_CURRENT_SOURCE_DIR}/../kitfs")
else()
    include(FetchContent)
    FetchContent_Declare(
        kitfs
        GIT_REPOSITORY https://github.com/deianvn/kitfs.git
        GIT_TAG v0.1
        GIT_SHALLOW TRUE
    )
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
if(DEFINED _mb_kitfs_dir)
    add_subdirectory("${_mb_kitfs_dir}" "${CMAKE_CURRENT_BINARY_DIR}/kitfs-build" EXCLUDE_FROM_ALL)
else()
    FetchContent_MakeAvailable(kitfs)
endif()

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
        if(MOVIEBLAST_ANDROID_LIBVLC_DIR)
            set(MOVIEBLAST_ANDROID_LIBVLC_SO "${MOVIEBLAST_ANDROID_LIBVLC_DIR}/${ANDROID_ABI}/libvlc.so")
        endif()
        if(MOVIEBLAST_ANDROID_LIBVLC_SO AND EXISTS "${MOVIEBLAST_ANDROID_LIBVLC_SO}" AND
           MOVIEBLAST_ANDROID_VLC_INCLUDE_DIR AND EXISTS "${MOVIEBLAST_ANDROID_VLC_INCLUDE_DIR}/vlc/vlc.h")
            add_library(movieblast_android_vlc SHARED IMPORTED)
            set_target_properties(movieblast_android_vlc PROPERTIES
                IMPORTED_LOCATION "${MOVIEBLAST_ANDROID_LIBVLC_SO}"
                INTERFACE_INCLUDE_DIRECTORIES "${MOVIEBLAST_ANDROID_VLC_INCLUDE_DIR}"
            )
            set(MOVIEBLAST_HAS_LIBVLC 1)
            set(MOVIEBLAST_VLC_TARGET movieblast_android_vlc)
        else()
            message(FATAL_ERROR
                "MovieBlast: Android LibVLC library or headers missing for ${ANDROID_ABI}. "
                "Run :app:extractAndroidLibVlc and provide MOVIEBLAST_ANDROID_LIBVLC_DIR "
                "and MOVIEBLAST_ANDROID_VLC_INCLUDE_DIR. "
                "Set MOVIEBLAST_ENABLE_LIBVLC=OFF only for mock-player builds.")
        endif()
    elseif(CMAKE_SYSTEM_NAME STREQUAL "tvOS")
        set(_tvvlc_fw "${CMAKE_CURRENT_SOURCE_DIR}/.deps/tvvlckit/TVVLCKit-binary/TVVLCKit.xcframework/tvos-arm64/TVVLCKit.framework")
        set(_tvvlc_inc "${CMAKE_CURRENT_SOURCE_DIR}/.deps/libvlc-android/include")
        if(EXISTS "${_tvvlc_fw}/TVVLCKit" AND EXISTS "${_tvvlc_inc}/vlc/vlc.h")
            set(MOVIEBLAST_TVOS_VLC_FRAMEWORK "${_tvvlc_fw}")
            set(MOVIEBLAST_VLC_INCLUDE_DIR "${_tvvlc_inc}")
            set(MOVIEBLAST_VLC_LIBRARY "${_tvvlc_fw}")
            set(MOVIEBLAST_HAS_LIBVLC 1)
        endif()
    else()
        set(_vlc_search_roots "")
        if(MOVIEBLAST_VLC_DIR)
            list(APPEND _vlc_search_roots "${MOVIEBLAST_VLC_DIR}")
        endif()
        if(APPLE AND NOT CMAKE_SYSTEM_NAME STREQUAL "tvOS")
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
    KitFS::core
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
    KitFS::core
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
if(ANDROID)
    target_link_libraries(movieblast_media PRIVATE Kit2D::core)
endif()
movieblast_enable_warnings(movieblast_media)

# -----------------------------------------------------------------------------
# Module 3: movieblast_ui (Kit2D, Unicode subtitle renderer, TV App)
# -----------------------------------------------------------------------------
set(MOVIEBLAST_UI_SOURCES
    src/platform/AppPlatform.cpp
    src/platform/Handoff.cpp
    src/platform/VideoOutput.cpp
    src/ui/MovieBlastApp.cpp
)
if(MOVIEBLAST_USE_TTF_SUBTITLES)
    list(APPEND MOVIEBLAST_UI_SOURCES src/subtitles/SubtitleRendererTtf.cpp)
elseif(APPLE)
    list(APPEND MOVIEBLAST_UI_SOURCES src/subtitles/SubtitleRendererSystem.cpp)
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
)
if(MOVIEBLAST_USE_TTF_SUBTITLES)
    target_link_libraries(movieblast_ui PUBLIC Kit2D::text)
    if(NOT ANDROID)
        target_compile_definitions(movieblast_ui PRIVATE
            MOVIEBLAST_SUBTITLE_FONT_PATH="${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/NotoSans-Regular.ttf")
    endif()
endif()
if(APPLE AND NOT MOVIEBLAST_USE_TTF_SUBTITLES)
    target_link_libraries(movieblast_ui PUBLIC Kit2D::system-text)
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
            Kit2D::game-runtime
            log
            android
        )
    else()
        target_link_libraries(movieblast PRIVATE movieblast_ui Kit2D::game-runtime log android)
    endif()
    target_link_options(movieblast PRIVATE -Wl,-Bsymbolic -Wl,--exclude-libs,ALL)
elseif(CMAKE_SYSTEM_NAME STREQUAL "tvOS")
    add_executable(movieblast MACOSX_BUNDLE app/main.cpp)
    set_target_properties(movieblast PROPERTIES
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/targets/tvos/Info.plist.in"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.movieblast.tv"
        MACOSX_BUNDLE_BUNDLE_NAME "MovieBlast"
        BUILD_RPATH "@executable_path/Frameworks"
        INSTALL_RPATH "@executable_path/Frameworks"
    )
    if(MOVIEBLAST_TVOS_VLC_FRAMEWORK)
        set_property(TARGET movieblast APPEND PROPERTY XCODE_EMBED_FRAMEWORKS "${MOVIEBLAST_TVOS_VLC_FRAMEWORK}")
        set_target_properties(movieblast PROPERTIES XCODE_EMBED_FRAMEWORKS_CODE_SIGN_ON_COPY YES)
    endif()
    target_link_libraries(movieblast PRIVATE movieblast_ui Kit2D::game-runtime)
else()
    add_executable(movieblast app/main.cpp)
    target_link_libraries(movieblast PRIVATE movieblast_ui Kit2D::game-runtime)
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
if(MOVIEBLAST_BUILD_TESTS AND NOT ANDROID AND NOT CMAKE_SYSTEM_NAME STREQUAL "tvOS")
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
    kit2d_headless_test(movieblast_app_tests)
endif()
