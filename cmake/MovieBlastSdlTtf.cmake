# SDL3_ttf's official Android AAR includes FreeType and HarfBuzz internally and
# depends only on SDL3 and Android system libraries (no additional Java runtime).
if(ANDROID AND NOT TARGET SDL3_ttf::SDL3_ttf)
    set(MOVIEBLAST_ANDROID_TTF_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.deps/sdl3-ttf-android"
        CACHE PATH "Official SDL3_ttf Android development package cache")
    set(_ttf_module "${MOVIEBLAST_ANDROID_TTF_DIR}/unpacked/prefab/modules/SDL3_ttf-shared")
    if(NOT EXISTS "${_ttf_module}/libs/android.${ANDROID_ABI}/libSDL3_ttf.so")
        file(MAKE_DIRECTORY "${MOVIEBLAST_ANDROID_TTF_DIR}")
        set(_ttf_zip "${MOVIEBLAST_ANDROID_TTF_DIR}/SDL3_ttf-devel-3.2.2-android.zip")
        file(DOWNLOAD
            "https://github.com/libsdl-org/SDL_ttf/releases/download/release-3.2.2/SDL3_ttf-devel-3.2.2-android.zip"
            "${_ttf_zip}"
            EXPECTED_HASH SHA256=48e534daf88eec5c7f0c95fa6ca0e8a5f38f5fc7276824573131cebc403ee14c
            TLS_VERIFY ON)
        file(ARCHIVE_EXTRACT INPUT "${_ttf_zip}" DESTINATION "${MOVIEBLAST_ANDROID_TTF_DIR}")
        file(ARCHIVE_EXTRACT INPUT "${MOVIEBLAST_ANDROID_TTF_DIR}/SDL3_ttf-3.2.2.aar"
            DESTINATION "${MOVIEBLAST_ANDROID_TTF_DIR}/unpacked")
    endif()
    add_library(SDL3_ttf::SDL3_ttf SHARED IMPORTED GLOBAL)
    set_target_properties(SDL3_ttf::SDL3_ttf PROPERTIES
        IMPORTED_LOCATION "${_ttf_module}/libs/android.${ANDROID_ABI}/libSDL3_ttf.so"
        INTERFACE_INCLUDE_DIRECTORIES "${_ttf_module}/include"
        INTERFACE_LINK_LIBRARIES SDL3::SDL3)
elseif(NOT TARGET SDL3_ttf::SDL3_ttf)
    find_package(SDL3_ttf 3.2 CONFIG REQUIRED)
endif()
