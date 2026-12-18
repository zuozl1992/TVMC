# FindFFmpeg.cmake - Cross-platform FFmpeg discovery
#
# This module finds FFmpeg libraries and creates imported targets:
#   FFmpeg::avformat
#   FFmpeg::avcodec
#   FFmpeg::avutil
#   FFmpeg::swscale
#   FFmpeg::swresample
#
# Strategy:
#   Windows: explicit FFMPEG_DIR, bundled SDK, then system prefixes.
#   Other platforms: pkg-config, then FFMPEG_DIR/Homebrew.

if(WIN32)
    include("${CMAKE_CURRENT_LIST_DIR}/FindFFmpegWindows.cmake")
else()
# Try pkg-config first
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(AVFORMAT QUIET IMPORTED_TARGET libavformat)
    pkg_check_modules(AVCODEC QUIET IMPORTED_TARGET libavcodec)
    pkg_check_modules(AVUTIL QUIET IMPORTED_TARGET libavutil)
    pkg_check_modules(SWSCALE QUIET IMPORTED_TARGET libswscale)
    pkg_check_modules(SWRESAMPLE QUIET IMPORTED_TARGET libswresample)
endif()

# If pkg-config found everything, create aliases
if(AVFORMAT_FOUND AND AVCODEC_FOUND AND AVUTIL_FOUND AND SWSCALE_FOUND AND SWRESAMPLE_FOUND)
    message(STATUS "FFmpeg found via pkg-config")
    
    # Create unified targets if not already defined
    if(NOT TARGET FFmpeg::avformat)
        add_library(FFmpeg::avformat ALIAS PkgConfig::AVFORMAT)
    endif()
    if(NOT TARGET FFmpeg::avcodec)
        add_library(FFmpeg::avcodec ALIAS PkgConfig::AVCODEC)
    endif()
    if(NOT TARGET FFmpeg::avutil)
        add_library(FFmpeg::avutil ALIAS PkgConfig::AVUTIL)
    endif()
    if(NOT TARGET FFmpeg::swscale)
        add_library(FFmpeg::swscale ALIAS PkgConfig::SWSCALE)
    endif()
    if(NOT TARGET FFmpeg::swresample)
        add_library(FFmpeg::swresample ALIAS PkgConfig::SWRESAMPLE)
    endif()
else()
    # Fall back to manual path
    if(APPLE)
        # Auto-detect Homebrew prefix
        execute_process(
            COMMAND brew --prefix ffmpeg
            OUTPUT_VARIABLE HOMEBREW_FFMPEG_PREFIX
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
        )
        if(HOMEBREW_FFMPEG_PREFIX AND EXISTS "${HOMEBREW_FFMPEG_PREFIX}")
            set(FFMPEG_DIR "${HOMEBREW_FFMPEG_PREFIX}" CACHE PATH "FFmpeg installation directory")
        endif()
    endif()
    
    if(NOT FFMPEG_DIR)
        message(FATAL_ERROR 
            "FFmpeg not found. Install FFmpeg and ensure pkg-config can find it, "
            "or set FFMPEG_DIR to the FFmpeg installation directory.\n"
            "  Linux: sudo apt install libavformat-dev libavcodec-dev libavutil-dev libswscale-dev libswresample-dev\n"
            "  macOS: brew install ffmpeg\n"
            "  Windows: Download FFmpeg and set -DFFMPEG_DIR=C:/path/to/ffmpeg"
        )
    endif()
    
    message(STATUS "FFmpeg found at: ${FFMPEG_DIR}")
    
    # Set paths
    set(FFMPEG_INCLUDE_DIRS "${FFMPEG_DIR}/include")
    
    set(FFMPEG_LIBRARY_DIRS "${FFMPEG_DIR}/lib")
    
    # Create imported targets
    foreach(_lib avformat avcodec avutil swscale swresample)
        if(NOT TARGET FFmpeg::${_lib})
            add_library(FFmpeg::${_lib} SHARED IMPORTED)
            set_target_properties(FFmpeg::${_lib} PROPERTIES
                IMPORTED_LOCATION "${FFMPEG_LIBRARY_DIRS}/lib${_lib}${CMAKE_SHARED_LIBRARY_SUFFIX}"
                INTERFACE_INCLUDE_DIRECTORIES "${FFMPEG_INCLUDE_DIRS}"
            )
            
            # Platform-specific library naming
            if(APPLE)
                # Homebrew may version the dylib
                file(GLOB _lib_candidates "${FFMPEG_LIBRARY_DIRS}/lib${_lib}*.dylib")
                if(_lib_candidates)
                    list(GET _lib_candidates 0 _lib_path)
                    set_target_properties(FFmpeg::${_lib} PROPERTIES
                        IMPORTED_LOCATION "${_lib_path}"
                    )
                endif()
            endif()
        endif()
    endforeach()
endif()
endif() # Non-Windows discovery

# Verify all targets exist
foreach(_lib avformat avcodec avutil swscale swresample)
    if(NOT TARGET FFmpeg::${_lib})
        message(FATAL_ERROR "FFmpeg::${_lib} target not created")
    endif()
endforeach()

# The application is maintained against FFmpeg 9 (libavformat/codec 63,
# libavutil 61, libswscale 10). Fail during configuration instead of letting
# incompatible headers or a stale local FFmpeg 8 path fail later at runtime.
include(CheckCXXSourceCompiles)
include(CMakePushCheckState)
cmake_push_check_state(RESET)
set(_FFMPEG_REQUIRED_INCLUDES ${AVFORMAT_INCLUDE_DIRS} ${AVCODEC_INCLUDE_DIRS}
    ${AVUTIL_INCLUDE_DIRS} ${SWSCALE_INCLUDE_DIRS} ${SWRESAMPLE_INCLUDE_DIRS} ${FFMPEG_INCLUDE_DIRS})
set(CMAKE_REQUIRED_INCLUDES ${_FFMPEG_REQUIRED_INCLUDES})
# Recheck when changing the SDK in an existing Qt Creator build directory.
unset(TVMC_FFMPEG9_HEADERS CACHE)
check_cxx_source_compiles("
    #include <libavformat/version_major.h>
    #include <libavcodec/version_major.h>
    #include <libavutil/version.h>
    #include <libswscale/version_major.h>
    #include <libswresample/version_major.h>
    static_assert(LIBAVFORMAT_VERSION_MAJOR == 63, \"FFmpeg 9 libavformat required\");
    static_assert(LIBAVCODEC_VERSION_MAJOR == 63, \"FFmpeg 9 libavcodec required\");
    static_assert(LIBAVUTIL_VERSION_MAJOR == 61, \"FFmpeg 9 libavutil required\");
    static_assert(LIBSWSCALE_VERSION_MAJOR == 10, \"FFmpeg 9 libswscale required\");
    static_assert(LIBSWRESAMPLE_VERSION_MAJOR == 7, \"FFmpeg 9 libswresample required\");
    int main() { return 0; }
" TVMC_FFMPEG9_HEADERS)
cmake_pop_check_state()
if(NOT TVMC_FFMPEG9_HEADERS)
    message(FATAL_ERROR "TVMC requires FFmpeg 9 development headers (libavformat/codec 63, libavutil 61, libswscale 10, libswresample 7)")
endif()

message(STATUS "FFmpeg targets: FFmpeg::avformat, FFmpeg::avcodec, FFmpeg::avutil, FFmpeg::swscale, FFmpeg::swresample")
