# Windows shared FFmpeg SDK discovery. The bundled path is relative to this file,
# so moving the checkout does not require editing machine-specific CMake paths.
set(FFMPEG_DIR "" CACHE PATH "FFmpeg SDK root containing include/, lib/, and bin/")
get_filename_component(_ffmpeg_bundled_root
    "${CMAKE_CURRENT_LIST_DIR}/../third_party/ffmpeg/windows-x64" ABSOLUTE)

if(FFMPEG_DIR)
    set(_ffmpeg_root "${FFMPEG_DIR}")
elseif(DEFINED ENV{FFMPEG_DIR} AND NOT "$ENV{FFMPEG_DIR}" STREQUAL "")
    set(_ffmpeg_root "$ENV{FFMPEG_DIR}")
elseif(EXISTS "${_ffmpeg_bundled_root}/include/libavformat/avformat.h")
    set(_ffmpeg_root "${_ffmpeg_bundled_root}")
else()
    # Includes CMAKE_PREFIX_PATH and normal system/environment prefixes.
    unset(_ffmpeg_system_include CACHE)
    find_path(_ffmpeg_system_include NAMES libavformat/avformat.h)
    if(_ffmpeg_system_include)
        get_filename_component(_ffmpeg_root "${_ffmpeg_system_include}" DIRECTORY)
    else()
        message(FATAL_ERROR
            "Windows FFmpeg SDK not found. Extract it into ${_ffmpeg_bundled_root} "
            "or set -DFFMPEG_DIR=C:/path/to/ffmpeg (include/, lib/, bin/ required).")
    endif()
endif()

get_filename_component(_ffmpeg_root "${_ffmpeg_root}" ABSOLUTE)
if(_ffmpeg_root STREQUAL _ffmpeg_bundled_root)
    if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR
       "${CMAKE_SYSTEM_PROCESSOR};${CMAKE_GENERATOR_PLATFORM};${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}" MATCHES "[Aa][Rr][Mm]")
        message(FATAL_ERROR
            "The bundled FFmpeg SDK is Windows x64. Select a matching x64 Qt Kit, "
            "or set FFMPEG_DIR to an SDK matching your target architecture.")
    endif()
endif()

# Keep auto-discovery out of the cache so moving the checkout remains portable.
set(FFMPEG_DIR "${_ffmpeg_root}")
set(FFMPEG_INCLUDE_DIRS "${FFMPEG_DIR}/include")
set(FFMPEG_LIBRARY_DIRS "${FFMPEG_DIR}/lib")
set(FFMPEG_BINARY_DIRS "${FFMPEG_DIR}/bin")
set(FFMPEG_RUNTIME_DLLS "")

foreach(_lib avformat avcodec avutil swscale)
    if(_lib STREQUAL "avutil")
        set(_version_header "${FFMPEG_INCLUDE_DIRS}/lib${_lib}/version.h")
    else()
        set(_version_header "${FFMPEG_INCLUDE_DIRS}/lib${_lib}/version_major.h")
    endif()
    if(NOT EXISTS "${_version_header}" OR
       NOT EXISTS "${FFMPEG_INCLUDE_DIRS}/lib${_lib}/${_lib}.h")
        message(FATAL_ERROR "FFmpeg ${_lib} development headers missing in ${FFMPEG_INCLUDE_DIRS}")
    endif()
    string(TOUPPER "${_lib}" _lib_upper)
    file(STRINGS "${_version_header}" _version_line
        REGEX "^#define[ \t]+LIB${_lib_upper}_VERSION_MAJOR[ \t]+[0-9]+")
    if(NOT _version_line)
        message(FATAL_ERROR "Cannot read ${_lib} ABI version from ${_version_header}")
    endif()
    string(REGEX REPLACE ".*VERSION_MAJOR[ \t]+([0-9]+).*" "\\1" _abi "${_version_line}")
    set(_dll "${FFMPEG_BINARY_DIRS}/${_lib}-${_abi}.dll")
    if(MINGW)
        set(_implib "${FFMPEG_LIBRARY_DIRS}/lib${_lib}.dll.a")
    else()
        set(_implib "${FFMPEG_LIBRARY_DIRS}/${_lib}.lib")
    endif()
    foreach(_file "${_dll}" "${_implib}")
        if(NOT EXISTS "${_file}")
            message(FATAL_ERROR "FFmpeg SDK file missing: ${_file}")
        endif()
    endforeach()
    if(NOT TARGET FFmpeg::${_lib})
        add_library(FFmpeg::${_lib} SHARED IMPORTED)
        set_target_properties(FFmpeg::${_lib} PROPERTIES
            IMPORTED_IMPLIB "${_implib}"
            IMPORTED_LOCATION "${_dll}"
            INTERFACE_INCLUDE_DIRECTORIES "${FFMPEG_INCLUDE_DIRS}")
    endif()
endforeach()

# Include indirect FFmpeg dependencies such as swresample, not just linked targets.
file(GLOB FFMPEG_RUNTIME_DLLS CONFIGURE_DEPENDS "${FFMPEG_BINARY_DIRS}/*.dll")
message(STATUS "Windows FFmpeg SDK: ${FFMPEG_DIR}")

function(tvmc_copy_ffmpeg_runtime target)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${FFMPEG_RUNTIME_DLLS} "$<TARGET_FILE_DIR:${target}>"
        COMMENT "Copying FFmpeg runtime DLLs for ${target}"
        COMMAND_EXPAND_LISTS VERBATIM)
endfunction()
