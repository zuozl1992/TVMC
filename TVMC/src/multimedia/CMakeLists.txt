add_library(iptv_multimedia STATIC
    stream_info.h
    stream_info.cpp
    stream_player.h
    stream_player.cpp
    pcm_output.h
    pcm_output.cpp
    video_decoder.h
    video_decoder.cpp
    stream_probe.h
    stream_probe.cpp
    scanner_stream_probe.h
    scanner_stream_probe.cpp
    direct_udp_input.h
    direct_udp_input.cpp
    ffmpeg_utils.h
    ffmpeg_utils.cpp
)

target_include_directories(iptv_multimedia PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(iptv_multimedia PUBLIC
    Qt::Core
    Qt::Gui
    Qt::Network
    iptv_core
    FFmpeg::avformat
    FFmpeg::avcodec
    FFmpeg::avutil
    FFmpeg::swscale
    FFmpeg::swresample
)

if(APPLE)
    find_library(TVMC_AUDIO_TOOLBOX AudioToolbox REQUIRED)
    target_link_libraries(iptv_multimedia PRIVATE "${TVMC_AUDIO_TOOLBOX}")
elseif(WIN32)
    target_link_libraries(iptv_multimedia PRIVATE winmm)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(ALSA QUIET)
    if(ALSA_FOUND)
        target_compile_definitions(iptv_multimedia PRIVATE TVMC_HAS_ALSA)
        target_link_libraries(iptv_multimedia PRIVATE ALSA::ALSA)
    endif()
endif()
